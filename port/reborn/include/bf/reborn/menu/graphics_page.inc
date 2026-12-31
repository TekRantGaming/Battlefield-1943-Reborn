  // The graphics settings as one list (docs/r2d/plan-graphics-page.md, version A, TekRantGaming's pick of 28 Dec 2026): what
  // Reborn has on Display and on Graphics with its four pages stands on one page. The marks at the left are places in the list,
  // the paper at the right says what the chosen row does, what it costs and when it applies. The rows are Reborn's own
  // (DisplayRows, GraphicsPageRows), so both pages write the same settings; here they are only put in order, some of them
  // joined, and explained. A part of Reborn's menu class, after game_menu_settings.inc.
  // BF_FEATURES_GRAPHICS_PAGE=0: Reborn's pages. BF_FEATURES_GRAPHICS_APPLY=1: changes wait for Apply, as on those pages.

  static bool GfxListOn() {
    static const bool on = [] { const char* v = std::getenv("BF_FEATURES_GRAPHICS_PAGE"); return !v || *v != '0'; }();
    return on;
  }
  static bool GfxWaits() {
    static const bool on = [] { const char* v = std::getenv("BF_FEATURES_GRAPHICS_APPLY"); return v && *v == '1'; }();
    return on;
  }

  enum GfxSection { kGfxQuality, kGfxScreen, kGfxSpeed, kGfxUpscaling, kGfxEdges, kGfxLight, kGfxWorld, kGfxPicture, kGfxRepair, kGfxSections };
  static constexpr const char* kGfxSectionNames[kGfxSections] = {N_("Quality"), N_("Screen"), N_("Performance"), N_("Upscaling"), N_("Edges and textures"),
                                                                 N_("Light and shadow"), N_("World"), N_("Picture"), N_("Repair")};

  // What the page says of a row. The costs have one sign for each choice, the last one also for all after it: 0 nothing,
  // 1 little, 2 some, 3 much, s saves some work, S saves much. Null: nothing is said.
  struct GfxWords {
    const char* old;  // the row's name on Reborn's pages
    int section;
    const char *name, *say, *card, *processor;
    bool fine = false;    // only with "Show fine tuning"
    bool preset = false;  // the presets set it
    const char* about[8] = {};  // a few words for each choice
  };
  static const std::vector<GfxWords>& GfxTable() {
    static const std::vector<GfxWords> kTable = {
        {"Graphics preset", kGfxQuality, N_("Graphics preset"), "", "11233", "11123"},
        {"Find the best settings again", kGfxQuality, N_("Auto detect settings"),  // the preset test's row (preset_test.inc)
         N_("Tests your PC for about a minute and picks the best preset that stays above 60 FPS. This replaces your own graphics changes."), nullptr, nullptr},
        {"Show fine tuning", kGfxQuality, N_("Show advanced settings"),
         N_("Shows more options for ambient occlusion, global illumination, depth of field and motion blur."), nullptr, nullptr},
        {"Window mode", kGfxScreen, N_("Window mode"),
         N_("Borderless fills the screen and makes it easy to Alt+Tab. Fullscreen also lets you pick a different resolution."),
         nullptr, nullptr, false, false,
         {N_("A normal window"), N_("Fills the screen, easy to Alt+Tab"), N_("Fills the screen, any resolution")}},
        {"Monitor", kGfxScreen, N_("Monitor"), N_("Which monitor the game is shown on."), nullptr, nullptr},
        {"Across all monitors", kGfxScreen, N_("Use all monitors"),
         N_("Spreads the game over all monitors that are side by side, so you see more to the left and right. Menus stay on the middle one. Costs a lot of FPS."),
         "03", "01"},
        {"Window size", kGfxScreen, N_("Window size"), N_("The size of the game window. A smaller window gives you more FPS."), nullptr, nullptr},
        {"Resolution", kGfxScreen, N_("Resolution"), N_("Higher looks sharper. Lower gives you more FPS."), nullptr, nullptr},
        {"Aspect ratio", kGfxScreen, N_("Aspect ratio"),
         N_("On an ultrawide monitor, Fill screen shows more to the left and right. Letterbox keeps the original 16:9 picture with black bars."), nullptr, nullptr},
        {"Frame rate", kGfxSpeed, N_("Frame rate limit"),
         N_("The highest FPS the game will run at. Higher feels smoother but works your PC harder."), nullptr, nullptr},
        {"VSync", kGfxSpeed, "VSync", N_("Stops screen tearing, but adds a little input lag."), "0", "0"},
        {"Future frame rendering", kGfxSpeed, N_("Future frame rendering"),
         N_("Can raise your FPS, but adds input lag. Turn it off if aiming feels slow."), "0", "0"},
        {"Upscaler", kGfxUpscaling, N_("Upscaler"),
         N_("Runs the game at a lower resolution and scales it up to your screen. Usually the best way to get more FPS."), "0", "0", false, true},
        {"Upscaler mode", kGfxUpscaling, N_("Upscaler quality"),
         N_("Quality looks sharper. Performance gives you more FPS."), "0", "0", false, true},
        {"Upscaler sharpness", kGfxUpscaling, N_("Upscaler sharpness"), N_("Sharpens the upscaled picture. Only for AMD FSR 3.1 and FSR 4."), "01", "0"},
        {"Antialiasing", kGfxEdges, N_("Antialiasing"),
         N_("Smooths jagged edges. FXAA is the fastest but a little blurry. SMAA and CMAA 2 keep the picture sharper."), "01", "0", false, true,
         {N_("Jagged edges"), N_("Fastest, a little blurry"), N_("Sharp, smooths clear edges"), N_("Smooths more edges"),
          N_("Smooths long edges too"), N_("The best SMAA"), N_("The sharpest picture"), N_("Smooths faint edges too")}},
        {"MSAA", kGfxEdges, "MSAA",
         N_("Makes thin things like wires and masts look clean from far away. Costs FPS and video memory. The game can stutter for a few minutes after you change it."),
         "023", "0", false, true, {N_("Thin things can look broken up"), N_("Cleaner thin things"), N_("The cleanest, costs the most FPS")}},
        {"Sharpness", kGfxEdges, N_("Sharpness"), N_("Makes the picture look sharper."), "01", "0"},
        {"Texture filtering", kGfxEdges, N_("Texture filtering"), N_("Keeps the ground sharp in the distance. Costs almost no FPS."), "001", "0", false, true},
        {"Transparent edges", kGfxEdges, N_("Transparent edges"),
         N_("Smooth stops leaves and fences from flickering when you move. Original looks like the Xbox 360 version."), "01", "0"},
        {"Shadow quality", kGfxLight, N_("Shadow quality"),
         N_("Higher makes shadows sharper, but costs FPS and video memory."), "012", "0", false, true,
         {N_("The least detail"), N_("Clearly sharper"), N_("The sharpest shadows")}},
        {"Soft shadows", kGfxLight, N_("Soft shadows"), N_("Makes the edges of shadows softer, like in real sunlight."), "01", "0", false, true,
         {N_("Hard edges, like on the Xbox 360"), N_("Soft edges"), N_("Very soft edges")}},
        {"Ambient occlusion", kGfxLight, N_("Ambient occlusion"), N_("Adds soft shadows in corners and under objects, so the world looks less flat."),
         "01122", "0", false, true, {N_("No soft shadows"), N_("The fastest"), N_("Smoother"), N_("The best quality"), N_("Your advanced settings")}},
        {"AO strength", kGfxLight, N_("AO strength"), N_("How dark these soft shadows are."), "0", "0", true},
        {"AO quality", kGfxLight, N_("AO quality"), N_("Higher looks smoother but costs more FPS."), "112", "0", true},
        {"AO resolution", kGfxLight, N_("AO resolution"), N_("Half looks nearly the same and costs about half as much. Best for handhelds and slower PCs."), "112", "0", true},
        {"Global illumination", kGfxLight, N_("Global illumination"),
         N_("Sunlight bounces off the ground and walls and lights up what is next to them. Makes the light look more real."), "01222", "0", false, true,
         {N_("No bounced light"), N_("Only near you"), N_("Farther and smoother"), N_("The farthest and smoothest"), N_("Your advanced settings")}},
        {"GI quality", kGfxLight, N_("GI quality"), N_("Higher looks smoother but costs more FPS."), "122", "0", true},
        {"GI distance", kGfxLight, N_("GI distance"), N_("How far from you this light is shown."), "122", "0", true},
        {"Reflections", kGfxLight, N_("Reflections"),
         N_("Enhanced shows ships, the shore and the sky in the water. Does nothing in Classic matches."), "01", "0", false, true},
        {"Sun rays", kGfxLight, N_("Sun rays"), N_("Shows light beams around trees and buildings when you look towards the sun or moon."), "01", "0", false, true},
        {"Detail distance", kGfxWorld, N_("View distance"),
         N_("How far away trees, buildings and grass are shown in full detail. Lower it if your processor is slow. Grass does not go beyond 2x."),
         "0112222333", "0112222333", false, true},
        {"Fast clouds", kGfxWorld, N_("Fast clouds"), N_("Raises your FPS by drawing less detailed clouds. They look a bit softer when you turn quickly. Does nothing in Classic matches."), "0s", "0", false, true},
        {"Animation smoothing", kGfxWorld, N_("Animation smoothing"),
         N_("Experimental. Makes soldiers move more smoothly above 30 FPS. Your own hands and gun can still look choppy."), "0", "01"},
        {"ADS depth of field", kGfxWorld, N_("Depth of field"),
         N_("Blurs the back of your gun while you aim. Your sights and target stay sharp."), "01", "0", false, false,
         {N_("No blur"), N_("Light blur"), N_("Normal blur"), N_("Strong blur")}},
        {"Depth of field quality", kGfxWorld, N_("Depth of field quality"), N_("Higher makes the blur smoother but costs more FPS."), "112", "0", true},
        {"Brightness", kGfxPicture, N_("Brightness"), N_("Raise it if dark places are hard to see. The menus do not change."), "0", "0"},
        {"Gamma", kGfxPicture, N_("Gamma"), N_("Makes the whole picture lighter or darker. Black stays black and white stays white."), "0", "0"},
        {"Game brightness", kGfxPicture, N_("Game brightness"), N_("The brightness setting from the original game. Try Brightness and Gamma first."), "0", "0"},
        {"Motion blur", kGfxPicture, N_("Motion blur"), N_("Blurs the picture when you turn quickly. Higher makes the blur smoother. Also found under Accessibility."), "0112", "0"},
        {"Motion blur strength", kGfxPicture, N_("Motion blur strength"), N_("How strong the blur is."), "0", "0", true},
        {"Object motion blur", kGfxPicture, N_("Object motion blur"), N_("Also blurs soldiers and vehicles that move fast. Needs Motion blur."), "01", "0", true},
        {"Rebuild shaders", kGfxRepair, N_("Rebuild shaders"),
         N_("Fixes black textures and black bars. The next start takes longer while the game builds its shaders again."), nullptr, nullptr},
        {"Restore defaults", kGfxRepair, N_("Restore defaults"),
         N_("Resets everything from Upscaling to World. Your screen, frame rate and brightness settings stay."), nullptr, nullptr},
    };
    return kTable;
  }

  // What stands beside the rows of a list: the names of its sections, their marks and the pictures on the paper. The graphics
  // have one, each other page has its own (list_pages.inc).
  struct GfxLook {
    const char* log;  // the page's name in the log
    std::vector<const char*> sections;
    std::vector<int> icons;
    std::vector<const char*> pictures;
  };
  static const GfxLook& GfxOwnLook() {
    static const GfxLook look = [] {
      GfxLook l{"GRAPHICS", {std::begin(kGfxSectionNames), std::end(kGfxSectionNames)}, {},
                {"squad", "maps/coral-day", "destruction", "island", "maps/wake-day", "dawn", "maps/guadalcanal-day", "night", "storm"}};
      for (int i = 0; i < kGfxSections; ++i) l.icons.push_back(i);
      return l;
    }();
    return look;
  }
  const GfxLook* gfx_look_ = &GfxOwnLook();  // of the page that is drawn
  std::string GfxSectionName(int section) const {
    const char* const name = gfx_look_->sections[size_t(section)];
    return gfx_look_ == &ListSearchLook() ? Sentence(TR(name)) : std::string(TR(name));  // the search has the pages' names
  }

  struct GfxRow {
    SettingRow row;
    const GfxWords* words = nullptr;
    int section = kGfxRepair;
    std::string reason;  // why it cannot be changed, said in the row
    std::vector<std::string> about;  // of the choices, where the table cannot know them
    std::string card, processor;     // the same
    std::string more;    // a second text on the paper
    std::set<int> closed;  // choices that are shown and cannot be taken here: `about` says why
    // Of the other pages (list_pages.inc).
    bool tabs = false;      // its choices stand beside each other, and say whose rows the ones below are
    int device = -1;        // Controls: 0 the keyboard and mouse, 1 the controller
    bool known = false;     // how it comes is known: the choice or the value, and what the row shows then
    int as_index = 0;
    float as_value = 0;
    std::string as_shown;
    bool Changed() const { return known && (row.slider ? std::fabs(row.val - as_value) > row.step * 0.25f : row.index != as_index); }
    std::string Key() const { return std::to_string(section) + "/" + row.name; }  // one name can stand in two sections
    const char* Name() const { return words && words->name ? words->name : row.name.c_str(); }
    std::string Shown() const {
      if (row.slider) return row.format ? row.format(row.val) : std::to_string(row.val);
      if (row.options.empty()) return TR(row.value);
      return TR(row.options[size_t(std::clamp(row.index, 0, int(row.options.size()) - 1))]);
    }
    bool Strip() const { return words && words == &GfxTable().front(); }
    bool Can() const { return !row.disabled && (row.choose || row.slider || row.activate); }
    bool Opens() const { return !row.disabled && row.choose && row.options.size() > 2 && !Strip(); }
    // The next choice to that side that can be taken, or the one it has.
    int Next(int by) const {
      for (int i = row.index + by; i >= 0 && i < int(row.options.size()); i += by)
        if (!closed.count(i)) return i;
      return row.index;
    }
  };

  std::string gfx_open_;  // the row whose choices are open under it (its Key), or none
  int gfx_pick_ = 0;      // the choice that one is on there
  bool gfx_hidden_ = false;       // the page is away, to see the picture
  bool gfx_from_search_ = false;  // the search was opened from this page: it ends here again
  bool gfx_to_head_ = false;      // jumped to a section: its name goes to the top of the list
  bool gfx_by_wheel_ = false;     // the list was scrolled by hand: the marks go by what is in sight
  bool gfx_defaults_ask_ = false;
  float gfx_scroll_ = 0;          // where the list is drawn, on its way to scroll_
  std::map<std::string, std::string> gfx_base_;  // what the preset that is measured against shows, by the rows' old names
  std::string gfx_base_name_;
  double gfx_base_at_ = -100;
  double gfx_keep_until_ = -1;    // "Keep this?": when it goes back by itself
  std::string gfx_keep_on_, gfx_keep_mode_, gfx_keep_monitor_, gfx_keep_across_;  // the screen of before

  // The choices of ambient occlusion and global illumination as one: what Medium, High and Ultra have.
  static constexpr const char* kGfxAo[3][2] = {{"1", "half"}, {"2", "auto"}, {"3", "full"}};
  static constexpr const char* kGfxGi[3][2] = {{"1", "1"}, {"2", "2"}, {"3", "3"}};
  SettingRow GfxLevels(const char* name, const char* mode, const char* first, const char* second, const char* const (*levels)[2]) {
    SettingRow r{"", name, ""};
    r.options = {TR("Off"), TR("Low"), TR("Medium"), TR("High")};
    if (Truthy(Cvar(mode))) {
      r.index = -1;
      for (int i = 0; i < 3; ++i)
        if (PresetValueMatches(first, Cvar(first), levels[i][0]) && PresetValueMatches(second, Cvar(second), levels[i][1])) r.index = i + 1;
      if (r.index < 0) r.index = 4, r.options.push_back(TR("Custom"));
    }
    r.choose = [this, mode, first, second, levels](int i) {
      if (i > 3) return;
      if (i > 0) SetCvar(first, levels[i - 1][0]), SetCvar(second, levels[i - 1][1]);
      SetCvar(mode, i > 0 ? "1" : "0");
    };
    return r;
  }

  // One row for all upscalers: those that only make the picture larger (native_x_renderer_scaling) and those that remember
  // the pictures before (bf_temporal). Reborn has a row for each.
  std::string GfxUpscaler() {
    if (const std::string t = Cvar("bf_temporal"); t == "dlss" || t == "fsr4" || t == "fsr" || t == "xess") return t;
    std::string s = Cvar("native_x_renderer_scaling");
    if (s == "nis" && settings_.Get("nis_support", "") != "1") s = "fsr";
    return s == "fsr" ? "fsr1" : s == "nis" || s == "metalfx" ? s : "off";
  }
  static bool GfxRemembers(const std::string& upscaler) { return upscaler == "dlss" || upscaler == "fsr4" || upscaler == "fsr" || upscaler == "xess"; }
  static const char* GfxUpscalerName(const std::string& upscaler) {
    static constexpr std::pair<const char*, const char*> kNames[] = {{"fsr1", "AMD FSR 1"}, {"nis", "NVIDIA NIS"}, {"metalfx", "Apple MetalFX"},
                                                                     {"fsr", "AMD FSR 3.1"}, {"fsr4", "AMD FSR 4"}, {"xess", "Intel XeSS"}, {"dlss", "NVIDIA DLSS"}};
    for (const auto& [value, name] : kNames)
      if (upscaler == value) return name;
    return TR("Off");
  }
  // How many times larger than what is drawn the screen is (port/renderer/features/temporal/choice.h has the same).
  double GfxRatio(const std::string& upscaler) {
    if (upscaler == "off") return 1;
    if (!GfxRemembers(upscaler)) return UpscalerRatio(Cvar("bf_upscaler_mode"));
    static constexpr std::tuple<const char*, double, double> kRatios[] = {
        {"ultra_quality_plus", 1.3, 1.3}, {"ultra_quality", 1.5, 1.5}, {"quality", 1.5, 1.7}, {"balanced", 1.7, 2.0}, {"performance", 2.0, 2.3}, {"ultra_performance", 3.0, 3.0}};
    const std::string mode = Cvar("bf_temporal_mode");
    for (const auto& [name, usual, xess] : kRatios)
      if (mode == name) return upscaler == "xess" ? xess : usual;
    return 1;
  }
  // The game never draws fewer than 720 rows: in half a window of split screen that can be more than the half has.
  bool GfxDrawsLess(const std::string& upscaler) {
    const auto [w, h] = GfxPicture();
    const auto drawn = DrawnSizeFor(w, h, GfxRatio(upscaler));
    return float(drawn.first) * float(drawn.second) < 0.95f * float(w) * float(h);
  }
  // The game's picture on the window, in pixels. Over several monitors it is wider than this page (row.h).
  static std::pair<int, int> GfxPicture() {
    const ImGuiIO& io = ImGui::GetIO();
    if (const bf::screens::Spread across = bf::screens::spread()) return {across.picture_width, across.height};
    return {int(std::lround(io.DisplaySize.x * io.DisplayFramebufferScale.x)), int(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y))};
  }
  // Measured at 4K on an RTX 4070 Ti (docs/r2d/plan-graphics-page.md): FSR 1 gives far more speed than those that remember. At the
  // screen's own size these save nothing and cost.
  std::string GfxUpscalerCost(const std::string& upscaler) {
    if (upscaler == "off") return "0";
    if (GfxRatio(upscaler) <= 1 || !GfxDrawsLess(upscaler)) return GfxRemembers(upscaler) ? "2" : "1";
    return GfxRemembers(upscaler) ? "s" : "S";
  }
  std::string GfxDrawn(const std::string& upscaler) {
    const auto [w, h] = GfxPicture();
    const auto drawn = DrawnSizeFor(w, h, GfxRatio(upscaler));
    const auto size = [](int x, int y) { return std::to_string(x) + " \xC3\x97 " + std::to_string(y); };
    return settings_.Get("fullscreen", "") == "on" ? TRF("Runs at {} on your {} screen.", size(drawn.first, drawn.second), size(w, h))
                                                   : TRF("Runs at {} in your {} window.", size(drawn.first, drawn.second), size(w, h));
  }
  GfxRow GfxUpscalerRow(SettingRow* spatial, SettingRow* temporal) {
    GfxRow out;
    std::vector<std::string> values = {"off", "fsr1"};
    if (settings_.Get("nis_support", "") == "1") values.push_back("nis");
#if defined(__APPLE__)
    values.push_back("metalfx");
#endif
    if (temporal)  // only what its maker says runs on this card (TemporalChoices)
      for (const auto& [title, value] : TemporalChoices())
        if (GfxRemembers(value)) values.push_back(value);
    // One that runs on this card and brings nothing at this size stands there grey (DlssPays has the limit).
    const bool no_gain = temporal && settings_.Get("temporal_support", "").find(",dlss,") != std::string::npos && !DlssPays();
    if (no_gain && std::find(values.begin(), values.end(), "dlss") == values.end())
      values.insert(std::find_if(values.begin(), values.end(), GfxRemembers), "dlss");  // where it stands at 4K
    static const std::map<std::string, const char*> kAbout = {
        {"off", N_("Full resolution, lowest FPS")}, {"fsr1", N_("The most FPS, for any graphics card")}, {"nis", N_("Like FSR 1, made by NVIDIA")},
        {"metalfx", N_("Made by Apple for its own chips")}, {"fsr", N_("Less flicker, but fewer FPS than FSR 1")}, {"fsr4", N_("AMD's newest, for its newest cards")},
        {"xess", N_("Like FSR 3.1, made by Intel")}, {"dlss", N_("Less flicker, for RTX cards")}};
    const std::string now = GfxUpscaler();
    out.row = SettingRow{"", "Upscaler", ""};
    for (const std::string& v : values) {
      if (v == now) out.row.index = int(out.row.options.size());
      out.row.options.push_back(v == "off" ? std::string(TR("Off")) : GfxUpscalerName(v)), out.about.push_back(TR(kAbout.at(v)));
      if (v != "dlss" || !no_gain) continue;
      out.about.back() = TR("Needs 4K or higher");
      if (v != now) out.closed.insert(int(out.row.options.size()) - 1);
    }
    if (temporal) out.row.start_key = temporal->start_key;
    out.row.choose = [this, values, pick = spatial ? spatial->choose : nullptr](int i) {
      const std::string& v = values[size_t(i)];
      // What the picture was drawn at stays, whichever row had it.
      const std::string was = GfxUpscaler(), mode = GfxRemembers(was) ? Cvar("bf_temporal_mode") : Cvar("bf_upscaler_mode");
      const bool known = mode == "quality" || mode == "balanced" || mode == "performance";
      if (GfxRemembers(v)) {
        if (known && !GfxRemembers(was) && was != "off") SetCvar("bf_temporal_mode", mode);
        SetCvar("bf_temporal", v);
        return;
      }
      settings_.values.erase("upscaler_auto");  // the player's own pick: no NVIDIA NIS by itself after it (NoteNisSupport)
      if (known && GfxRemembers(was) && v != "off") SetCvar("bf_upscaler_mode", mode);
      // First off with the one that remembers: ApplyUpscaler brings back what that one stood in for.
      if (GfxRemembers(was)) SetCvar("bf_temporal", "off");
      SetCvar("native_x_renderer_scaling", v == "off" ? "bilinear" : v == "fsr1" ? "fsr" : v);
    };
    if (now != "off") out.more = GfxDrawn(now);
    if (no_gain) out.more += (out.more.empty() ? "" : " ") + std::string(TR("NVIDIA DLSS needs 4K or higher. Below that it does not raise your FPS."));
    out.card = GfxUpscalerCost(now), out.processor = "0";
    return out;
  }

  // One picture over a row of monitors (rex::ui::ShowOn). No row where there is one monitor alone.
  bool GfxAcross() {
    return Cvar("monitors_across") == "true" && settings_.Get("fullscreen", "off") == "on" && !ParseDisplayMode(settings_.Get("fullscreen_mode", "desktop"));
  }
  bool GfxAcrossRow(GfxRow& g) {
    using Why = bf::screens::Row::Why;
    const int monitor = std::atoi(settings_.Get("monitor", "0").c_str());
    const bf::screens::Row row = rex::ui::RowOfDisplays(monitor);
    if (row.why == Why::kOne || (row.why == Why::kSystem && rex::ui::GetDisplays().size() < 2)) return false;
    g.row = SettingRow{"", "Across all monitors", "", {TR("Off"), TR("On")}, GfxAcross() ? 1 : 0};
    if (row.why == Why::kApart) g.reason = TR("Your monitors are not side by side");
    else if (row.why == Why::kSystem) g.reason = TR("Not available on Wayland");
    else if (bf::reborn::split_screen::first() || bf::reborn::split_screen::second()) g.reason = TR("Not in split screen");
    else if (Cvar("native_x_renderer_fill_screen") == "false") g.reason = TR("Set Aspect ratio to Fill screen first");
    g.row.disabled = !g.reason.empty();
    if (row.why == Why::kFits) {
      const auto say = [&g](const std::string& text) { g.more += (g.more.empty() ? "" : " ") + text; };
      if (row.screens.size() % 2 == 0) say(TRF("The middle of your view is on monitor {}, not on the gap between two. This costs extra FPS.", row.main + 1));
      if (row.cut) say(TRF("Your monitors do not line up, so only the {} pixel rows they share are used.", row.window.height));
      if (row.narrower) say(TR("The view stops at the width of three 16:9 monitors. Anything beyond that stays black."));
    }
    g.row.choose = [this, monitor](int i) {
      settings_.values["cvar.monitors_across"] = i ? "true" : "false";
      if (i) settings_.values["fullscreen"] = "on", settings_.values["fullscreen_mode"] = "desktop";
      settings_.Save();
      if (!window_ || !window_()) return;
      if (i) ApplyFullscreenMode(window_(), monitor, "desktop");
      rex::ui::ShowOn(window_(), monitor, i != 0);
      if (i && fullscreen_) fullscreen_(true);
    };
    return true;
  }

  // Every row of the page, in the table's order. A row of Reborn's that the table does not know comes at the end of World, so
  // none is ever lost.
  std::vector<GfxRow> GfxRows(bool fine) {
    std::vector<SettingRow> all = DisplayRows();
    for (SettingRow& r : GraphicsPageRows()) all.push_back(std::move(r));
    for (SettingRow& r : AccessibilityRows())
      if (r.name == "Motion blur" || r.name == "Motion blur strength" || r.name == "Object motion blur") all.push_back(std::move(r));
    const auto find = [&all](const char* name) -> SettingRow* {
      for (SettingRow& r : all)
        if (r.name == name) return &r;
      return nullptr;
    };
    const std::string upscaler = GfxUpscaler();
    const bool remembers = GfxRemembers(upscaler);
    std::set<std::string> used = {"Main menu background", "Refresh rate", "Spatial upscaler", "Spatial upscaler mode", "ADS depth of field strength"};
    std::vector<GfxRow> out;
    for (const GfxWords& w : GfxTable()) {
      GfxRow g;
      SettingRow* const r = find(w.old);
      used.insert(w.old);
      const std::string_view name = w.old;
      if (name == "Graphics preset") {
        g.row = SettingRow{"", w.old, ""};
        for (const auto& p : GraphicsPresets()) g.row.options.push_back(p.name);
        g.row.index = CurrentGraphicsPreset();
        g.row.choose = [this](int i) { ApplyGraphicsPreset(size_t(i), ""); };
      } else if (name == "Find the best settings again") {
        g.row = FitRow();
        g.row.value = TR("Start");
      } else if (name == "Show fine tuning") {
        g.row = SettingRow{"", w.old, "", {TR("Off"), TR("On")}, settings_.Get("graphics_fine_tuning", "") == "1" ? 1 : 0};
        g.row.choose = [this](int i) { settings_.values["graphics_fine_tuning"] = i ? "1" : "0", settings_.Save(); };
      } else if (name == "Restore defaults") {
        g.row = SettingRow{"", w.old, ""};
        g.row.value = TR("Restore");
        g.row.activate = [this] { gfx_defaults_ask_ = true, popup_row_ = 0; };
      } else if (name == "Upscaler") {
        g = GfxUpscalerRow(find("Spatial upscaler"), r);
      } else if (name == "Upscaler mode") {
        SettingRow* const spatial = find("Spatial upscaler mode");
        if (spatial && !remembers) g.row = *spatial;
        else if (r) g.row = *r;
        else continue;
        g.row.name = w.old;
        if (upscaler == "off") g.row.disabled = true, g.reason = TR("Choose an upscaler first");
        else g.more = GfxDrawn(upscaler);
        g.card = GfxUpscalerCost(upscaler), g.processor = "0";
      } else if (name == "Across all monitors") {
        if (!GfxAcrossRow(g)) continue;
      } else if (name == "Window mode" && r) {
        g.row = *r;
        g.row.choose = [this, choose = r->choose](int i) {  // a new choice is for one monitor
          settings_.values["cvar.monitors_across"] = "false";
          rex::cvar::SetFlagByName("monitors_across", "false");
          choose(i);
          if (window_ && window_()) rex::ui::ShowOn(window_(), std::atoi(settings_.Get("monitor", "0").c_str()), false);
        };
      } else if (name == "Ambient occlusion") {
        g.row = GfxLevels(w.old, "native_ao_mode", "native_ao_samples", "native_ao_quality", kGfxAo);
      } else if (name == "Global illumination") {
        g.row = GfxLevels(w.old, "native_gi_mode", "native_gi_quality", "native_gi_distance", kGfxGi);
      } else if (name == "ADS depth of field") {
        SettingRow* const strength = find("ADS depth of field strength");
        if (!r || !strength) continue;
        g.row = SettingRow{"", w.old, ""};
        g.row.options = {TR("Off")};
        for (const std::string& o : strength->options) g.row.options.push_back(o);
        g.row.index = r->index ? strength->index + 1 : 0;
        g.row.choose = [on = r->choose, how = strength->choose](int i) {
          if (i > 0) how(i - 1);
          on(i > 0 ? 1 : 0);
        };
      } else if (r) {
        g.row = *r;
      } else {
        continue;
      }
      if (w.fine && !fine) continue;
      g.words = &w, g.section = w.section;
      if (name == "Resolution" || name == "Window size") {  // the refresh rate is a fact of the same screen
        if (SettingRow* const rate = find("Refresh rate"); rate && !rate->value.empty()) {
          if (g.row.options.empty()) g.row.value += "  \xC2\xB7  " + rate->value;
          else if (name == "Resolution") g.row.options[size_t(std::clamp(g.row.index, 0, int(g.row.options.size()) - 1))] += "  \xC2\xB7  " + rate->value;
          g.more = rate->help;
        }
        if (const bf::screens::Spread across = bf::screens::spread(); across && name == "Resolution")
          g.row.value = std::to_string(across.width) + " \xC3\x97 " + std::to_string(across.height) + g.row.value.substr(std::min(g.row.value.size(), g.row.value.find("  \xC2\xB7")));
        if (g.row.options.empty()) g.reason = TR("Set by your desktop");
      } else if (name == "Antialiasing" || name == "MSAA") {
        if (g.row.disabled) g.reason = remembers ? TRF("{} already does this", GfxUpscalerName(upscaler)) : TR(g.row.note);
      } else if (name == "Sharpness") {
        if (g.row.disabled) g.reason = TRF("{} already does this", GfxUpscalerName(upscaler));
      } else if (name == "Upscaler sharpness") {
        if (g.row.disabled) g.reason = upscaler == "off" ? std::string(TR("Choose an upscaler first")) : remembers ? TRF("Not with {}", GfxUpscalerName(upscaler)) : TRF("{} already does this", GfxUpscalerName(upscaler));
      } else if (g.row.disabled && g.reason.empty()) {
        g.reason = TR(g.row.note);
      }
      out.push_back(std::move(g));
    }
    for (SettingRow& r : all) {
      if (used.count(r.name)) continue;
      GfxRow g;
      g.section = kGfxWorld, g.row = r;
      if (r.disabled) g.reason = TR(r.note);
      auto at = std::find_if(out.begin(), out.end(), [](const GfxRow& o) { return o.section > kGfxWorld; });
      out.insert(at, std::move(g));
    }
    return out;
  }
  // The same rows for the settings' search, with Reborn's words and theirs.
  std::vector<SettingRow> GfxSearchRows() {
    std::vector<SettingRow> out;
    for (GfxRow& g : GfxRows(true)) {
      if (g.Strip() || g.row.name == "Show fine tuning" || g.row.name == "Restore defaults") continue;  // they need the page
      SettingRow r = std::move(g.row);
      if (!g.closed.empty()) {  // Reborn's page knows no grey choice: it gets the others
        std::vector<std::string> options;
        std::vector<int> at;
        int index = 0;
        for (int i = 0; i < int(r.options.size()); ++i) {
          if (g.closed.count(i)) continue;
          if (i == r.index) index = int(at.size());
          options.push_back(r.options[size_t(i)]), at.push_back(i);
        }
        r.options = std::move(options), r.index = index;
        r.choose = [at, choose = r.choose](int i) { choose(at[size_t(i)]); };
      }
      if (g.words) r.help = std::string(TR(g.words->say)) + (g.more.empty() ? "" : " " + g.more), r.name = g.words->name;
      r.section = kGfxSectionNames[g.section];
      if (r.disabled) r.note = g.reason;
      out.push_back(std::move(r));
    }
    return out;
  }
  // The main menu's picture is no setting of the match's: its row stands under Gameplay.
  std::vector<SettingRow> GfxGameplayRows() {
    std::vector<SettingRow> rows = GameplayRows();
    if (page_ == Page::kSettings)
      for (SettingRow& r : DisplayRows())
        if (r.name == "Main menu background") r.section = N_("Menu"), rows.push_back(std::move(r));
    return rows;
  }

  // ---- the preset: the one chosen for this PC, the one that the player's mix began as, and what differs
  std::string GfxChosen(std::string* mode = nullptr) {
    const auto [w, h] = GfxPicture();
    const recommended::Recommendation rec = RecommendationAt(w, h,
                                                             Cvar("native_x_renderer_fill_screen") != "false");
    // What the preset test found on this PC counts before the table (preset_test.inc).
    if (const FitAnswer kept = FitKept(); FitHolds(kept) && kept.preset < int(GraphicsPresets().size())) {
      if (mode) *mode = kept.mode;
      return GraphicsPresets()[size_t(kept.preset)].name;
    }
    if (mode) *mode = rec.mode;
    const std::string made = settings_.Get("auto_detect_preset", "");
    return !made.empty() && !rec.from_table ? made : std::string(recommended::kPresetNames[rec.preset]);
  }
  static int GfxPresetAt(const std::string& name) {
    const auto& presets = GraphicsPresets();
    for (size_t i = 0; i < presets.size(); ++i)
      if (name == presets[i].name) return int(i);
    return -1;
  }
  // The button that the strip begins on: the preset in use, else the one the mix began as, else the one for this PC.
  int GfxStripStart(int now) {
    if (now < 0) now = GfxPresetAt(settings_.Get("graphics_preset", ""));
    return std::max(0, now >= 0 ? now : GfxPresetAt(GfxChosen()));
  }
  // What the rows would show with that preset: they are built as if it waited for Apply.
  void GfxMeasure(const std::string& name) {
    const double now = ImGui::GetTime();
    const int at = GfxPresetAt(name);
    if (at < 0 || (name == gfx_base_name_ && now >= gfx_base_at_ && now - gfx_base_at_ < 0.5)) return;
    gfx_base_name_ = name, gfx_base_at_ = now;
    std::map<std::string, std::string> as_preset;
    for (const auto& [cvar, value] : GraphicsPresets()[size_t(at)].settings)
      as_preset[cvar] = PresetValueMatches(cvar, Cvar(cvar), value) ? Cvar(cvar) : std::string(value);
    const bool was = defer_graphics_;
    const std::set<std::string> read = gfx_cvars_;
    defer_graphics_ = true;
    std::swap(gfx_pending_, as_preset);
    gfx_base_.clear();
    for (const GfxRow& g : GfxRows(true))
      if (g.words && g.words->preset) gfx_base_[g.words->old] = g.Shown();
    std::swap(gfx_pending_, as_preset);
    defer_graphics_ = was, gfx_cvars_ = read;
  }
  int GfxChanges(const std::vector<GfxRow>& rows) const {
    int n = 0;
    for (const GfxRow& g : rows)
      if (g.words && g.words->preset)
        if (const auto it = gfx_base_.find(g.words->old); it != gfx_base_.end() && it->second != g.Shown()) ++n;
    return n;
  }
  void GfxDefaults() {
    const std::set<std::string> read = std::move(gfx_cvars_);
    const bool was = defer_graphics_;
    gfx_cvars_.clear();
    defer_graphics_ = true;
    (void)GraphicsPageRows();  // names every setting of theirs (Cvar), and none of the screen's
    RestoreGraphicsDefaults();
    if (!GfxWaits()) ApplyGraphicsPending();
    defer_graphics_ = was, gfx_cvars_ = read;
    gfx_base_at_ = -100;
  }

  // ---- a change that can leave a dark screen goes back by itself
  static constexpr double kGfxKeepSeconds = 15;
  bool GfxKeepAsks() const { return gfx_keep_until_ >= 0; }
  void GfxKeepBack(const char* why) {
    REXLOG_INFO("BF settings: GRAPHICS the screen of before again ({})", why);
    gfx_keep_until_ = -1;
    settings_.values["fullscreen"] = gfx_keep_on_, settings_.values["fullscreen_mode"] = gfx_keep_mode_;
    settings_.values["monitor"] = gfx_keep_monitor_, settings_.values["cvar.monitors_across"] = gfx_keep_across_;
    settings_.Save();
    const int monitor = std::atoi(gfx_keep_monitor_.c_str());
    if (window_) ApplyFullscreenMode(window_(), monitor, gfx_keep_mode_);
    if (window_ && window_()) rex::ui::ShowOn(window_(), monitor, gfx_keep_across_ == "true");
    if (fullscreen_) fullscreen_(gfx_keep_on_ == "on");
  }
  // Each frame, on any page: a match can end or begin while it asks.
  void GfxKeepTick() {
    if (GfxKeepAsks() && ImGui::GetTime() > gfx_keep_until_) GfxKeepBack("nobody kept it");
  }

  // Every change goes through here, for the log and for what has to follow it.
  void GfxChoose(const GfxRow& g, int next) {
    const std::string name = g.row.name;
    REXLOG_INFO("BF settings: {} / {} -> {}", gfx_look_->log, name, g.row.options[size_t(next)]);
    const bool screen = name == "Window mode" || name == "Resolution" || name == "Monitor" || name == "Across all monitors";
    const std::string monitor = settings_.Get("monitor", "0"), across = Cvar("monitors_across");
    const std::string on = settings_.Get("fullscreen", "off"), mode = settings_.Get("fullscreen_mode", "desktop");
    rex::ui::Window* const window = window_ ? window_() : nullptr;
    const int shown_on = window ? rex::ui::DisplayOf(std::atoi(monitor.c_str()), window).number : 0;
    g.row.choose(next);
    gfx_base_at_ = list_as_at_ = -100;
    // The monitor where the game is already, by its own number: nothing changes, so there is nothing to ask.
    if (name == "Monitor" && window && rex::ui::DisplayOf(std::atoi(settings_.Get("monitor", "0").c_str()), window).number == shown_on) return;
    if (screen && next != g.row.index && settings_.Get("fullscreen", "") != "on") {
      gfx_keep_until_ = -1;  // a window is always seen
    } else if (screen && next != g.row.index) {
      if (!GfxKeepAsks()) gfx_keep_on_ = on, gfx_keep_mode_ = mode, gfx_keep_monitor_ = monitor, gfx_keep_across_ = across;
      gfx_keep_until_ = ImGui::GetTime() + kGfxKeepSeconds, popup_row_ = 0;
    }
  }
  void GfxSlide(const GfxRow& g, float v, const char* by) {
    v = std::clamp(v, g.row.lo, g.row.hi);
    if (std::fabs(v - g.row.val) < g.row.step * 0.25f) return;
    REXLOG_INFO("BF settings: {} / {} -> {}{}", gfx_look_->log, g.row.name, g.row.format ? g.row.format(v) : fmt::format("{}", v), by);
    g.row.set(v);
    gfx_base_at_ = list_as_at_ = -100;
  }
  // Left and right on a row: to the next choice, and no farther than the last one.
  void GfxStep(const GfxRow& g, int by) {
    if (g.row.disabled || g.Strip()) return;
    if (g.row.slider) return GfxSlide(g, g.row.val + float(by) * g.row.step, "");
    if (!g.row.choose || g.row.options.empty()) return;
    const int next = g.Next(by);
    if (next != g.row.index) GfxChoose(g, next);
  }

  // The renderer is on its way to what the two rows of the upscaler ask for, and the picture still comes from the one of
  // before. A change that is over at once does not flash a word.
  bool GfxChanging(const GfxRow& g) {
    static double since = -1;
    const double now = ImGui::GetTime();
    if (!bf::reborn::upscaler_back().changing.load()) since = -1;
    else if (since < 0 || since > now) since = now;
    return since >= 0 && now - since > 0.3 && (g.row.name == "Upscaler" || g.row.name == "Upscaler mode");
  }

  // ---- drawing
  static void GfxTick(ImDrawList* d, ImVec2 c, float r, ImU32 col) {
    const ImVec2 p[] = {ImVec2(c.x - r * 0.75f, c.y + r * 0.05f), ImVec2(c.x - r * 0.2f, c.y + r * 0.6f), ImVec2(c.x + r * 0.8f, c.y - r * 0.65f)};
    d->AddPolyline(p, 3, col, 0, std::max(1.0f, r * 0.3f));
  }
  static void GfxArrow(ImDrawList* d, ImVec2 c, float r, int way, ImU32 col) {  // -1 left, 1 right, 0 down
    if (way == 0) d->AddTriangleFilled(ImVec2(c.x - r, c.y - r * 0.7f), ImVec2(c.x + r, c.y - r * 0.7f), ImVec2(c.x, c.y + r * 0.8f), col);
    else d->AddTriangleFilled(ImVec2(c.x - 0.6f * r * float(way), c.y - r), ImVec2(c.x - 0.6f * r * float(way), c.y + r), ImVec2(c.x + 0.8f * r * float(way), c.y), col);
  }
  static void GfxIcon(ImDrawList* d, const Stage& st, int section, ImVec2 c, float r, ImU32 col) {
    if (section >= kGfxSections) return ListIcon(d, st, section, c, r, col);
    const float t = std::max(1.0f, st(1.3f));
    const auto line = [&](float x0, float y0, float x1, float y1) { d->AddLine(ImVec2(c.x + x0 * r, c.y + y0 * r), ImVec2(c.x + x1 * r, c.y + y1 * r), col, t); };
    const auto box = [&](float x0, float y0, float x1, float y1) { d->AddRect(ImVec2(c.x + x0 * r, c.y + y0 * r), ImVec2(c.x + x1 * r, c.y + y1 * r), col, 0, 0, t); };
    switch (section) {
      case kGfxQuality: box(-0.9f, -0.1f, -0.35f, 0.8f), box(0.05f, -0.8f, 0.6f, 0.8f); break;
      case kGfxScreen: box(-1, -0.75f, 1, 0.45f), line(0, 0.45f, 0, 0.8f), line(-0.45f, 0.8f, 0.45f, 0.8f); break;
      case kGfxSpeed:
        d->PathArcTo(ImVec2(c.x, c.y + r * 0.5f), r, -3.14159f, 0, 20), d->PathStroke(col, 0, t);
        line(0, 0.5f, 0.45f, -0.05f);
        break;
      case kGfxUpscaling: box(-0.9f, -0.1f, 0.05f, 0.8f), line(0.1f, -0.1f, 0.9f, -0.85f), line(0.3f, -0.85f, 0.9f, -0.85f), line(0.9f, -0.85f, 0.9f, -0.25f); break;
      case kGfxEdges: line(-0.95f, 0.75f, 0.9f, -0.75f), line(0.9f, -0.75f, 0.9f, 0.75f), line(0.9f, 0.75f, -0.95f, 0.75f); break;
      case kGfxLight:
        d->AddCircle(c, r * 0.4f, col, 20, t);
        for (int i = 0; i < 8; ++i) {
          const float a = float(i) * 0.7853982f, x = std::cos(a), y = std::sin(a);
          line(x * 0.68f, y * 0.68f, x * 0.98f, y * 0.98f);
        }
        break;
      case kGfxWorld: line(-1, 0.7f, -0.35f, -0.55f), line(-0.35f, -0.55f, 0.1f, 0.25f), line(0.1f, 0.25f, 0.4f, -0.2f), line(0.4f, -0.2f, 1, 0.7f), line(1, 0.7f, -1, 0.7f); break;
      case kGfxPicture:
        d->PathArcTo(ImVec2(c.x, c.y + r * 0.62f), r * 1.18f, -2.55f, -0.59f, 16), d->PathStroke(col, 0, t);
        d->PathArcTo(ImVec2(c.x, c.y - r * 0.68f), r * 1.18f, 0.59f, 2.55f, 16), d->PathStroke(col, 0, t);
        d->AddCircle(c, r * 0.3f, col, 16, t);
        break;
      default: line(-0.85f, 0.8f, 0.15f, -0.15f), d->PathArcTo(ImVec2(c.x + r * 0.45f, c.y - r * 0.42f), r * 0.42f, -0.9f, 3.9f, 16), d->PathStroke(col, 0, t); break;
    }
  }
  // Text in the middle of a line's height, no wider than the room; its width.
  static float GfxText(ImDrawList* d, ImFont* f, float size, float x, float my, ImU32 col, const std::string& t, float room = 0, bool right = false) {
    if (room > 0) size = NpFit(f, size, t, room);
    const float w = kit::TextWidth(f, size, t);
    kit::PixelText(d, f, size, ImVec2(right ? x - w : x, my - size * 0.6f), col, t.c_str());
    return w;
  }
  // A text that is too long for the room even at this size, cut: the paper has the whole of it.
  static std::string GfxCut(ImFont* f, float size, const std::string& t, float room) {
    if (kit::TextWidth(f, size, t) <= room) return t;
    std::string s = t;
    while (s.size() > 1 && kit::TextWidth(f, size, s + "...") > room) {
      s.pop_back();
      while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
      if (!s.empty() && static_cast<unsigned char>(s.back()) >= 0xC0) s.pop_back();
    }
    return s + "...";
  }
  static float GfxTyped(ImDrawList* d, float size, float x, float my, ImU32 col, const std::string& t, float room = 0, bool right = false) {
    ImFont* const f = kit::GetFonts().typed;
    size *= 1.12f;
    if (room > 0) size = NpFit(f, size, t, room);  // not kit::Spaced: that makes the names of the upscalers small
    const float w = kit::TextWidth(f, size, t);
    kit::PixelText(d, f, size, ImVec2(right ? x - w : x, my - size * 0.62f), col, t.c_str());
    return w;
  }

  static void GfxSheet(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b) {
    for (int i = 4; i >= 1; --i) d->AddRectFilled(ImVec2(a.x - st(float(i)), a.y + st(1)), ImVec2(b.x + st(float(i)), b.y + st(2.0f + float(i))), IM_COL32(0, 0, 0, 22), st(4));
    kit::PaperArt(d, a, b);
  }
  // "Back to High": the preset's name with its capital (the prompts make a label in capitals small).
  static std::string GfxBackTo(const std::string& preset) {
    const std::string line = TRF("BACK TO {}", "\x01"), spoken = Sentence(line);
    std::string out = spoken;
    if (const size_t at = out.find('\x01'); at != std::string::npos) out.replace(at, 1, spoken == line ? Upper(TR(preset)) : std::string(TR(preset)));
    return out;
  }

  // The sign of LB, RB, LT or RT at the end of a bar, larger than in the prompts because the pictures are dark. No plate under it
  // (TekRantGaming, 28 Dec 2026). Its width.
  float GfxSign(ImDrawList* d, const Stage& st, kit::Button button, float x, float my) {
    const char* const key = button == kit::Button::kLT ? "PageUp" : button == kit::Button::kRT ? "PageDown" : KeyFor(button);
    return kit::Glyph(d, PromptStyle(), button, key, ImVec2(x, my), st(31), d != nullptr);
  }
  // The marks: places in the list. The mark that was clicked, or -1.
  // Over them stand LB and RB, that go from one to the next (TekRantGaming, 28 Dec 2026: they were only at the bottom of the
  // screen). `foot`: the room that the panel's lower part needs.
  int GfxMarkList(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, int here, const std::vector<GfxRow>& rows, float foot) {
    const kit::Fonts& f = kit::GetFonts();
    ScenePanel(d, a, b, st.u, 214);
    int clicked = -1;
    const int n = int(gfx_look_->sections.size());
    const float head = st(40), hy = a.y + head * 0.5f;
    {
      const float x0 = a.x + st(9), x1 = b.x - st(9), aw = st(17);
      const float lb = GfxSign(nullptr, st, kit::Button::kLB, 0, hy), rb = GfxSign(nullptr, st, kit::Button::kRB, 0, hy);
      const auto step = [&](ImVec2 r0, ImVec2 r1, int by) {
        const bool over = !rows.empty() && ImGui::IsMouseHoveringRect(r0, r1);
        if (over) d->AddRectFilled(r0, r1, IM_COL32(241, 234, 211, 30), st(3));
        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = GfxNextSection(rows, here, by);
      };
      step(ImVec2(a.x + 1, a.y + 1), ImVec2(x0 + lb + aw + st(4), a.y + head), -1), step(ImVec2(x1 - rb - aw - st(4), a.y + 1), ImVec2(b.x - 1, a.y + head), 1);
      GfxSign(d, st, kit::Button::kLB, x0, hy), GfxSign(d, st, kit::Button::kRB, x1 - rb, hy);
      // Up and down: the sections stand under each other.
      const float r = st(5.5f), lx = x0 + lb + st(11), rx = x1 - rb - st(11);
      d->AddTriangleFilled(ImVec2(lx - r, hy + r * 0.7f), ImVec2(lx + r, hy + r * 0.7f), ImVec2(lx, hy - r * 0.8f), kit::kGreenBright);
      GfxArrow(d, ImVec2(rx, hy), r, 0, kit::kGreenBright);
      const std::string word = TR("Sections");
      const float room = x1 - x0 - lb - rb - 2 * aw - st(8), size = NpFit(f.typed, st(14.5f), word, room);
      GfxTyped(d, size, (lx + rx - kit::TextWidth(f.typed, size, word)) * 0.5f, hy, kit::kGold, word, room);
      PanelRule(d, st, a.x + 1, b.x - 1, a.y + head);
    }
    const float h = std::min(st(41), (b.y - foot - a.y - head - st(5)) / float(std::max(1, n)));
    for (int i = 0; i < n; ++i) {
      const ImVec2 r0(a.x + 1, a.y + head + st(2) + float(i) * h), r1(b.x - 1, r0.y + h);
      const float my = (r0.y + r1.y) * 0.5f;
      const bool on = i == here, none = std::none_of(rows.begin(), rows.end(), [i](const GfxRow& g) { return g.section == i; });
      const bool over = !none && ImGui::IsMouseHoveringRect(r0, r1);
      if (on || over) d->AddRectFilled(r0, r1, on ? IM_COL32(143, 179, 79, 56) : IM_COL32(241, 234, 211, 22));
      if (on) d->AddRectFilled(r0, ImVec2(r0.x + st(4.5f), r1.y), kit::kGreenBright);
      const ImU32 ink = none ? kit::glass::kInk3 : kit::glass::kInk;
      GfxIcon(d, st, gfx_look_->icons[size_t(i)], ImVec2(a.x + st(30), my), st(9.5f), on ? ink : none ? ink : kit::glass::kInk2);
      GfxText(d, f.ui, st(25), a.x + st(51), my, ink, GfxSectionName(i), b.x - a.x - st(62));
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
    }
    return clicked;
  }
  // The next section that has rows, forward or back, round the end.
  int GfxNextSection(const std::vector<GfxRow>& rows, int from, int by) const {
    const int n = int(gfx_look_->sections.size());
    int to = from;
    for (int i = 0; i < n; ++i) {
      to = (to + by + n) % n;
      if (std::any_of(rows.begin(), rows.end(), [&](const GfxRow& g) { return g.section == to; })) break;
    }
    return to;
  }
  // What the top right says of the page, over the paper and as wide as it is.
  void GfxBadge(ImDrawList* d, const Stage& st, const std::string& words, bool good) {
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 a = st.P(892, 89), b = st.P(1237, 127);
    ScenePanel(d, a, b, st.u, 214);
    const float mark = good ? st(24) : 0, size = NpFit(f.ui_bold, st(23), words, b.x - a.x - st(30) - mark), w = kit::TextWidth(f.ui_bold, size, words);
    const float x = (a.x + b.x - w - mark) * 0.5f, my = (a.y + b.y) * 0.5f;
    if (good) GfxTick(d, ImVec2(x + st(7), my), st(7), kit::glass::kGreen);
    GfxText(d, f.ui_bold, size, x + mark, my, good ? kit::glass::kGreen : kit::glass::kInk, words);
  }
  // And the PC under them.
  int GfxMarks(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, int here, const std::vector<GfxRow>& rows, const std::string& gpu) {
    const kit::Fonts& f = kit::GetFonts();
    native_x_renderer::VideoMemory memory;
    const bool known = native_x_renderer::QueryVideoMemory(&memory) && memory.used > 0 && std::max(memory.heap_size, memory.budget) > 0;
    const float foot = known ? st(94) : st(60), x = a.x + st(18), x1 = b.x - st(18), top = b.y - foot;
    const int clicked = GfxMarkList(d, st, a, b, here, rows, foot);
    PanelRule(d, st, a.x + 1, b.x - 1, top);
    GfxTyped(d, st(12.5f), x, top + st(18), kit::kGold, TR("Your PC"), x1 - x);
    GfxText(d, f.ui, st(22.5f), x, top + st(40), kit::glass::kInk, gpu.empty() ? std::string(TR("Not known yet")) : gpu, x1 - x);
    if (known) {
      const double gb = 1024.0 * 1024.0 * 1024.0, all = double(memory.heap_size ? memory.heap_size : memory.budget) / gb, used = double(memory.used) / gb;
      const std::string words = fmt::format("{:.1f} / {:.0f} GB", used, all);
      const float w = GfxText(d, f.ui, st(19), x1, top + st(63), kit::glass::kInk, words, 0, true);
      GfxText(d, f.ui, st(19), x, top + st(63), kit::glass::kInk2, TR("Video memory"), x1 - x - w - st(8));
      const float part = float(std::clamp(used / std::max(all, 0.1), 0.0, 1.0)), y = top + st(77);
      d->AddRectFilled(ImVec2(x, y), ImVec2(x1, y + st(6)), IM_COL32(241, 234, 211, 46), st(3));
      d->AddRectFilled(ImVec2(x, y), ImVec2(x + std::max(st(6), (x1 - x) * part), y + st(6)), part > 0.9f ? kit::kStamp : kit::kGreenBright, st(3));
    }
    return clicked;
  }

  struct GfxLine {
    enum What { kHead, kStrip, kRow, kPick, kTabs } what;
    int row, pick;
    float y, h;
  };

  // The presets as buttons. Left and right only move along them, A or a click takes one (TekRantGaming, 13 Nov 2026).
  void GfxStrip(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, const GfxRow& g, ImVec2 a, ImVec2 b, bool sel, bool live, const std::string& mix,
                const std::string& chosen) {
    const kit::Fonts& f = kit::GetFonts();
    const int n = int(g.row.options.size());
    const ImU32 edge = sel ? kit::kRule : IM_COL32(241, 234, 211, 60);
    if (!sel) preset_cursor_ = -1;
    else if (preset_cursor_ < 0) preset_cursor_ = GfxStripStart(g.row.index);
    if (sel && (in.left || in.right)) preset_cursor_ = std::clamp(preset_cursor_ + (in.left ? -1 : 1), 0, n - 1);
    const float x0 = a.x + st(18), x1 = b.x - st(18), gap = st(7), w = (x1 - x0 - gap * float(n - 1)) / float(n), y0 = a.y + st(10), y1 = y0 + st(38);
    int take = -1;
    for (int i = 0; i < n; ++i) {
      const ImVec2 r0(x0 + float(i) * (w + gap), y0), r1(r0.x + w, y1);
      const bool on = i == g.row.index, over = live && ImGui::IsMouseHoveringRect(r0, r1), cur = sel && i == preset_cursor_;
      if (over && sel && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) preset_cursor_ = i;
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) take = i;
      if (on) d->AddRectFilled(r0, r1, kit::kGreen, st(3));
      else if (cur || over) d->AddRectFilled(r0, r1, sel ? kit::kPaperLight : IM_COL32(241, 234, 211, 26), st(3));
      d->AddRect(r0, r1, cur ? kit::kStamp : on ? kit::kGreen : edge, st(3), 0, cur ? st(2.2f) : st(1.2f));
      const std::string name = TR(g.row.options[size_t(i)]);
      const float my = (y0 + y1) * 0.5f;
      const float mark = on ? st(20) : 0, size = NpFit(f.ui_bold, st(22.5f), name, w - mark - st(12)), tw = kit::TextWidth(f.ui_bold, size, name);
      const float x = (r0.x + r1.x - tw - mark) * 0.5f;
      const ImU32 ink = on ? kit::kCream : sel ? kit::kInk : kit::glass::kInk;
      if (on) GfxTick(d, ImVec2(x + st(7), my), st(7), ink);
      GfxText(d, f.ui_bold, size, x + mark, my, ink, name);
      if (g.row.options[size_t(i)] == chosen) {  // under its own button
        const std::string words = TR("Recommended for your PC");
        const ImU32 green = sel ? kit::paper::kGreen : kit::glass::kGreen;
        const float ns = st(11.5f), most = w + st(56), nw = std::min(most, kit::TextWidth(f.typed, ns * 1.12f, words));
        const float nx = std::clamp((r0.x + r1.x - nw + st(15)) * 0.5f, x0 + st(15), x1 - nw);
        GfxTick(d, ImVec2(nx - st(9), y1 + st(16)), st(5.5f), green);
        GfxTyped(d, ns, nx, y1 + st(16), green, words, most);
      }
    }
    if (!mix.empty()) GfxText(d, f.ui, st(18), x0, y1 + st(16), sel ? kit::kInk : kit::glass::kInk, mix, w * 2);
    if (sel && in.accept) take = preset_cursor_, in.accept = false;
    if (take >= 0) {
      preset_cursor_ = take;
      GfxChoose(g, take);
    }
  }

  // The list. `live` false: a question is over the page.
  void GfxList(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, const std::vector<GfxRow>& rows, ImVec2 a, ImVec2 b, bool live, const std::string& mix,
               const std::string& chosen, int& here) {
    const kit::Fonts& f = kit::GetFonts();
    ScenePanel(d, a, b, st.u, 214);
    const int count = int(rows.size());
    const float top = a.y + 1, view = b.y - a.y - 2;
    // Where each line is.
    std::vector<GfxLine> lines;
    float total = 0;
    int open_row = -1;
    const auto put = [&](GfxLine::What what, int row, int pick, float h) { lines.push_back({what, row, pick, total, h}), total += h; };
    for (int i = 0; i < count; ++i) {
      if (i == 0 || rows[size_t(i)].section != rows[size_t(i - 1)].section) put(GfxLine::kHead, i, 0, st(32));
      if (rows[size_t(i)].tabs) {
        put(GfxLine::kTabs, i, 0, st(52));
        continue;
      }
      put(rows[size_t(i)].Strip() ? GfxLine::kStrip : GfxLine::kRow, i, 0, rows[size_t(i)].Strip() ? st(78) : st(37));
      if (rows[size_t(i)].Key() == gfx_open_ && rows[size_t(i)].Opens()) {
        open_row = i;
        for (int p = 0; p < int(rows[size_t(i)].row.options.size()); ++p) put(GfxLine::kPick, i, p, st(33));
      }
    }
    total += st(6);
    const bool over_list = live && ImGui::IsMouseHoveringRect(a, b);
    const bool mouse_moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
    if (over_list && io.MouseWheel != 0) scroll_ -= io.MouseWheel * st(74), gfx_by_wheel_ = true;
    // What has to be in sight: the chosen row with its head, or the choice in its open list.
    static double moved_at = -1;
    if (in.up || in.down || in.left || in.right || in.accept || in.prev_tab || in.next_tab) gfx_by_wheel_ = false, moved_at = ImGui::GetTime();
    if (gfx_to_head_)
      for (const GfxLine& l : lines)
        if (l.what == GfxLine::kHead && l.row == row_) scroll_ = l.y;
    gfx_to_head_ = false;
    if (!gfx_by_wheel_ && (moved_at == ImGui::GetTime() || slider_drag_ < 0 && !mouse_moved)) {
      for (const GfxLine& l : lines) {
        const bool want = open_row >= 0 ? l.what == GfxLine::kPick && l.pick == gfx_pick_ : l.row == row_ && l.what != GfxLine::kHead && l.what != GfxLine::kPick;
        if (!want) continue;
        const float lead = open_row >= 0 ? st(70) : st(32), after = open_row >= 0 ? st(33) : st(37);
        if (l.y - lead < scroll_) scroll_ = l.y - lead;
        if (l.y + l.h + after - scroll_ > view) scroll_ = l.y + l.h + after - view;
      }
    }
    scroll_ = std::clamp(scroll_, 0.0f, std::max(0.0f, total - view));
    gfx_scroll_ += (scroll_ - gfx_scroll_) * (1 - std::exp(-PanelStep(io) * 22));
    if (std::fabs(scroll_ - gfx_scroll_) < 0.5f) gfx_scroll_ = scroll_;
    if (gfx_by_wheel_)
      for (const GfxLine& l : lines)
        if (l.what != GfxLine::kHead && l.y + l.h * 0.5f >= gfx_scroll_) { here = rows[size_t(l.row)].section; break; }
    // ---- the lines
    int next_open = -2;  // -2 as it is, -1 closed, else the row to open
    d->PushClipRect(ImVec2(a.x, top), ImVec2(b.x, b.y - 1), true);
    const float x0 = a.x + st(19), x1 = b.x - st(18);
    for (const GfxLine& l : lines) {
      const GfxRow& g = rows[size_t(l.row)];
      const float y = top + l.y - gfx_scroll_, my = y + l.h * 0.5f;
      if (y + l.h < top - st(4) || y > b.y) continue;
      const ImVec2 r0(a.x + 1, y), r1(b.x - 1, y + l.h);
      const bool hover = over_list && ImGui::IsMouseHoveringRect(r0, r1);
      const bool clicked = hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
      if (l.what == GfxLine::kHead) {
        GfxTyped(d, st(13), a.x + st(17), my + st(1), kit::kGold, GfxSectionName(g.section), x1 - x0);
        ListColumns(d, st, rows, l.row, a, x1, my + st(1));
        PanelRule(d, st, r0.x, r1.x, r1.y - 1);
        continue;
      }
      if (l.what == GfxLine::kPick) {
        const bool cur = l.pick == gfx_pick_, on = l.pick == g.row.index;
        if (hover && mouse_moved) gfx_pick_ = l.pick;
        d->AddRectFilled(r0, r1, IM_COL32(241, 234, 211, 16));
        const bool closed = g.closed.count(l.pick) != 0;
        if (cur) d->AddRectFilled(r0, r1, closed ? IM_COL32(241, 234, 211, 30) : kit::kGreen), d->AddRectFilled(r0, ImVec2(r0.x + st(4.5f), r1.y), kit::kStamp);
        if (on) GfxTick(d, ImVec2(a.x + st(51), my), st(7), kit::kCream);
        const std::string name = TR(g.row.options[size_t(l.pick)]);
        std::string about = size_t(l.pick) < g.about.size() ? g.about[size_t(l.pick)] : std::string();
        if (about.empty() && g.words && l.pick < 8 && g.words->about[l.pick]) about = TR(g.words->about[l.pick]);
        const float nx = a.x + st(75), ax = a.x + st(218);
        GfxText(d, f.ui_bold, st(22.5f), nx, my, closed ? kit::glass::kInk3 : kit::glass::kInk, name, about.empty() ? x1 - nx : ax - nx - st(8));
        if (!about.empty()) GfxText(d, f.ui, st(20.5f), ax, my, cur && !closed ? kit::kCream : kit::glass::kInk2, about, x1 - ax);
        if (!closed && (clicked || (cur && live && in.accept))) {
          next_open = -1, row_ = l.row;
          if (!on) GfxChoose(g, l.pick);
        }
        continue;
      }
      if (hover && mouse_moved && slider_drag_ < 0 && open_row < 0) row_ = l.row;
      const bool sel = l.row == row_, can = g.Can();
      if (sel) PanelPaper(d, st, ImVec2(r0.x, r0.y + 1), ImVec2(r1.x - st(1), r1.y - 1), 1, true);
      else if (hover) d->AddRectFilled(r0, r1, IM_COL32(241, 234, 211, 14));
      if (l.what == GfxLine::kStrip) {
        Input strip_in = live ? in : Input{};
        GfxStrip(d, io, st, strip_in, g, r0, r1, sel, live, mix, chosen);
        continue;
      }
      if (l.what == GfxLine::kTabs || !g.row.slots.empty()) {
        Input row_in = live ? in : Input{};
        const bool taken = l.what == GfxLine::kTabs ? ListTabs(d, st, row_in, g, r0, r1, sel, live) : ListSlots(d, st, row_in, g, rows, l.row, r0, r1, x0, x1, sel, hover);
        if (taken) row_ = l.row, gfx_open_.clear();
        continue;
      }
      const ImU32 ink = can ? sel ? kit::kInk : kit::glass::kInk : sel ? kit::paper::kInk3 : kit::glass::kInk3;
      const ImU32 soft = sel ? kit::paper::kInk2 : kit::kGold;
      const std::string name = TR(g.Name());
      const float name_w = GfxText(d, f.ui, st(25), x0 + (sel ? st(2) : 0), my, ink, name, (x1 - x0) * 0.56f);
      float right = x1;
      const bool opens = g.Opens(), steps = !g.row.disabled && (g.row.slider || g.row.choose);
      const std::string shown = g.Shown();
      const bool turns = sel && steps;
      const float ar = st(5.2f), aw = st(19);
      const float x_right = right - st(6);
      const int last = int(g.row.options.size()) - 1;
      if (turns) {
        const bool end = g.row.slider ? g.row.val >= g.row.hi - 1e-4f : g.Next(1) == g.row.index;
        if (l.row == open_row) GfxArrow(d, ImVec2(x_right, my), ar, 0, kit::kStamp);
        else GfxArrow(d, ImVec2(x_right, my), ar, 1, end ? IM_COL32(34, 36, 27, 60) : kit::kStamp);
        right -= aw;
      }
      float widest = kit::TextWidth(f.ui_bold, st(25), shown);
      if (g.row.slider)
        for (const float edge : {g.row.lo, g.row.hi}) widest = std::max(widest, kit::TextWidth(f.ui_bold, st(25), g.row.format ? g.row.format(edge) : ""));
      const float room = right - x0 - name_w - st(40);
      const float value_w = GfxText(d, f.ui_bold, st(25), right, my, ink, GfxCut(f.ui_bold, st(19), shown, std::max(room, st(60))), std::max(room, st(60)), true);
      float left = right - (g.row.slider ? widest : value_w) - st(6);
      if (turns && l.row != open_row) {
        const bool end = g.row.slider ? g.row.val <= g.row.lo + 1e-4f : g.Next(-1) == g.row.index;
        GfxArrow(d, ImVec2(left - st(7), my), ar, -1, end ? IM_COL32(34, 36, 27, 60) : kit::kStamp);
      }
      const float x_left = left - st(7);
      left -= aw;
      if (GfxChanging(g)) left -= GfxTyped(d, st(11), left - st(4), my, soft, TR("Changing"), 0, true) + st(12);
      else if (Pending(g.row)) left -= GfxTyped(d, st(11), left - st(4), my, kit::kStamp, Sentence(TR("NEXT START")), 0, true) + st(12);
      else if (!g.reason.empty() && !can) GfxTyped(d, st(11.5f), right - value_w - st(12), my, soft, g.reason, right - value_w - st(12) - x0 - name_w - st(16), true);
      // The slider's bar, and the mouse on it.
      const float t0 = a.x + (b.x - a.x) * 0.5f, t1 = std::min(left - st(6), x1 - st(130));
      if (g.row.slider && t1 > t0 + st(30) && (can || g.reason.empty())) {  // a grey row says why in its place
        const float part = (g.row.val - g.row.lo) / std::max(1e-6f, g.row.hi - g.row.lo), at = t0 + (t1 - t0) * part;
        d->AddRectFilled(ImVec2(t0, my - st(2.5f)), ImVec2(t1, my + st(2.5f)), sel ? IM_COL32(34, 36, 27, 50) : IM_COL32(241, 234, 211, 50), st(2.5f));
        d->AddRectFilled(ImVec2(t0, my - st(2.5f)), ImVec2(at, my + st(2.5f)), sel ? kit::kGreen : kit::kGreenBright, st(2.5f));
        d->AddCircleFilled(ImVec2(at, my), st(sel ? 7.0f : 5.5f), sel ? kit::kInk : kit::kCream, 24);
        if (clicked && !g.row.disabled && io.MousePos.x >= t0 - st(10) && io.MousePos.x <= t1 + st(10)) slider_drag_ = l.row, slider_drag_name_ = g.row.name, row_ = l.row;
        if (live && slider_drag_ == l.row && slider_drag_name_ == g.row.name) {
          const float v = g.row.lo + (g.row.hi - g.row.lo) * std::clamp((io.MousePos.x - t0) / (t1 - t0), 0.0f, 1.0f);
          GfxSlide(g, std::round(v / g.row.step) * g.row.step, " (mouse)");
          continue;
        }
      }
      if (!live) continue;
      const bool on_arrow = turns && clicked && l.row != open_row;
      if (on_arrow && std::fabs(io.MousePos.x - x_right) < st(13)) GfxStep(g, 1);
      else if (on_arrow && std::fabs(io.MousePos.x - x_left) < st(13)) GfxStep(g, -1);
      else if (clicked && open_row >= 0 && l.row != open_row) next_open = -1, row_ = l.row;
      else if (clicked || (sel && open_row < 0 && in.accept)) {
        row_ = l.row;
        if (g.row.disabled) continue;
        if (g.row.activate) {
          REXLOG_INFO("BF settings: {} / {} opened", gfx_look_->log, g.row.name);
          g.row.activate();
        } else if (opens) {
          next_open = l.row == open_row ? -1 : l.row;
        } else if (g.row.choose && !g.row.options.empty()) {
          GfxChoose(g, (g.row.index + 1) % (last + 1));
        }
      } else if (sel && open_row < 0 && (in.left || in.right)) {
        GfxStep(g, in.left ? -1 : 1);
      }
    }
    d->PopClipRect();
    if (next_open == -1) gfx_open_.clear();
    else if (next_open >= 0) gfx_open_ = rows[size_t(next_open)].Key(), gfx_pick_ = std::max(0, rows[size_t(next_open)].row.index), row_ = next_open;
    if (total > view) {  // where one is in the list
      const float bx = b.x - st(6), y0 = a.y + st(8), y1 = b.y - st(8), h = (y1 - y0) * view / total;
      const float y = y0 + (y1 - y0 - h) * gfx_scroll_ / std::max(1.0f, total - view);
      d->AddRectFilled(ImVec2(bx, y0), ImVec2(bx + st(3.5f), y1), IM_COL32(241, 234, 211, 30), st(2));
      d->AddRectFilled(ImVec2(bx, y), ImVec2(bx + st(3.5f), y + h), kit::kKhakiDim, st(2));
    }
  }

  // The paper: what the chosen row is, what it costs, when it applies.
  void GfxPaper(ImDrawList* d, const Stage& st, const GfxRow& g, ImVec2 a, ImVec2 b, const std::string& base) {
    const kit::Fonts& f = kit::GetFonts();
    GfxSheet(d, st, a, b);
    const float ph = st(150), x = a.x + st(19), x1 = b.x - st(19), wrap = x1 - x;
    PanelPicture(d, a, ImVec2(b.x, a.y + ph), gfx_look_->pictures[size_t(g.section)]);
    std::string name = TR(g.Name()), say = g.words ? TR(g.words->say) : TR(g.row.help), more = g.more;
    int level = g.row.slider ? int(std::lround(g.row.val - g.row.lo)) : g.row.index;
    if (g.Strip()) {
      static constexpr const char* kSay[] = {N_("The most FPS. For integrated graphics and very old graphics cards."), N_("High FPS, with smoother edges than Potato. For handhelds and older graphics cards."),
                                             N_("Good looks and good FPS on cards like the GTX 1060 or RX 580 at 1080p."), N_("Better shadows and lighting. For an RTX 2060 or faster."),
                                             N_("The best graphics. For the fastest graphics cards.")};
      level = std::clamp(preset_cursor_ >= 0 ? preset_cursor_ : g.row.index, 0, int(std::size(kSay)) - 1);
      name = TR(g.row.options[size_t(level)]), say = TR(kSay[level]);
      more = TR("Changes all settings from Upscaling to World at once. You can still change each one yourself.");
      std::string mode;
      if (GfxChosen(&mode) == g.row.options[size_t(level)] && (mode == "balanced" || mode == "performance"))
        more += " " + TRF("Upscaler: {}", TR(mode == "balanced" ? "Balanced" : "Performance"));
    } else if (g.words && g.words->preset && !base.empty()) {
      if (const auto it = gfx_base_.find(g.words->old); it != gfx_base_.end() && it->second != g.Shown()) more += (more.empty() ? "" : " ") + TRF("{} preset: {}", TR(base), it->second);
    }
    float y = a.y + ph + st(16);
    const float cap = PanelCap(kit::GameFont::kHeadline, st(19), Upper(name), wrap);
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x, y), kit::kInk, Upper(name));
    y += st(19) + st(13);
    const std::string card = !g.card.empty() ? g.card : g.words && g.words->card ? g.words->card : "";
    const std::string processor = !g.processor.empty() ? g.processor : g.words && g.words->processor ? g.words->processor : "";
    const float foot = b.y - st(16), costs = card.empty() ? foot - st(26) : foot - st(104);
    // Smaller where a language needs more room.
    float s1 = st(23.5f), s2 = st(22);
    const auto height = [&] { return kit::WrappedHeight(f.ui, s1, say, wrap) + (more.empty() ? 0 : st(5) + kit::WrappedHeight(f.ui, s2, more, wrap)); };
    while (y + height() > costs - st(6) && s1 > st(12)) s1 *= 0.96f, s2 *= 0.96f;
    y += kit::Wrapped(d, f.ui, s1, ImVec2(x, y), kit::kInk, say, wrap) + st(5);
    if (!more.empty()) kit::Wrapped(d, f.ui, s2, ImVec2(x, y), kit::paper::kInk2, more, wrap);
    if (!card.empty()) {
      d->AddRectFilled(ImVec2(x, costs), ImVec2(x1, costs + std::max(1.0f, st(1.2f))), kit::kRule);
      GfxTyped(d, st(12.5f), x, costs + st(16), kit::paper::kInk2, TR("Performance cost"), wrap);
      const std::string names[] = {TR("Graphics card"), TR("Processor")};
      const float names_w = std::min(st(136), std::max(kit::TextWidth(f.ui, st(20), names[0]), kit::TextWidth(f.ui, st(20), names[1])));
      for (int i = 0; i < 2; ++i) {
        const std::string& signs = i == 0 ? card : processor;
        const char sign = signs.empty() ? '0' : signs[std::min(size_t(std::max(level, 0)), signs.size() - 1)];
        const float my = costs + st(39) + float(i) * st(24), bx = x + names_w + st(14);
        GfxText(d, f.ui, st(20), x, my, kit::kInk, names[i], names_w);
        const bool saves = sign == 's' || sign == 'S';
        const std::string word = sign == 's' ? TR("more FPS") : sign == 'S' ? TR("much more FPS") : sign == '0' ? TR("none") : sign == '1' ? TR("low") : sign == '2' ? TR("medium") : TR("high");
        float wx = bx + st(16);
        if (saves) {
          GfxArrow(d, ImVec2(bx + st(5), my), st(5), 0, kit::paper::kGreen);
        } else {
          for (int k = 0; k < 3; ++k) {
            const ImVec2 b0(bx + float(k) * st(26), my - st(4.5f)), b1(b0.x + st(22), my + st(4.5f));
            if (k < sign - '0') d->AddRectFilled(b0, b1, kit::kInk, st(1));
            else d->AddRect(b0, b1, kit::kInk, st(1), 0, st(1.2f));
          }
          wx = bx + st(3 * 26 + 10);
        }
        GfxText(d, f.ui_bold, st(20), wx, my, saves ? kit::paper::kGreen : kit::kInk, word, x1 - wx);
      }
    }
    const bool start = !g.row.start_key.empty() && (g.row.start_key.rfind("cvar.bf_temporal", 0) != 0 || bf::reborn::upscaler_back().next_start.load()) &&
                       (g.row.start_key.rfind("cvar.native_x_renderer_upscale", 0) != 0);
    const bool later = start || g.row.name == "Rebuild shaders";
    const bool waits = GfxWaits() && !gfx_pending_.empty();
    const std::string when = waits ? TRF("Changes not applied yet: {}", gfx_pending_.size()) : later ? std::string(TR("Applies after a restart")) : std::string(TR("Applies at once"));
    const ImU32 col = later || waits ? kit::paper::kRed : kit::paper::kGreen;
    if (!later && !waits) GfxTick(d, ImVec2(x + st(6), foot - st(4)), st(5.5f), col);
    GfxText(d, f.ui, st(19), later || waits ? x : x + st(18), foot - st(4), col, when, wrap - st(18));
  }

  // The page is away: only the chosen row stays, along the foot, so that one sees at once what a change does.
  void GfxAlone(ImDrawList* d, const Stage& st, Input& in, const GfxRow& g) {
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 a = st.P(340, 604), b = st.P(940, 646);
    const float my = (a.y + b.y) * 0.5f;
    GfxSheet(d, st, a, b);
    d->AddRectFilled(a, ImVec2(a.x + st(4.7f), b.y), kit::kStamp, st(2), ImDrawFlags_RoundCornersLeft);
    const std::string shown = g.Strip() ? TR(g.row.options[size_t(std::clamp(preset_cursor_, 0, int(g.row.options.size()) - 1))]) : g.Shown();
    const float w = GfxText(d, f.ui, st(24), a.x + st(20), my, kit::kInk, TR(g.Name()), st(270));
    const bool steps = !g.row.disabled && (g.row.choose || g.row.slider);
    float right = b.x - st(18);
    if (steps) GfxArrow(d, ImVec2(right - st(5), my), st(5.5f), 1, kit::kStamp), right -= st(20);
    const float vw = GfxText(d, f.ui_bold, st(24), right, my, g.row.disabled ? kit::paper::kInk3 : kit::kInk, shown, right - a.x - st(60) - w, true);
    if (steps) GfxArrow(d, ImVec2(right - vw - st(14), my), st(5.5f), -1, kit::kStamp);
    if (GfxChanging(g)) GfxTyped(d, st(11), right - vw - st(28), my, kit::paper::kInk2, TR("Changing"), right - vw - st(40) - a.x - st(20) - w, true);
    if (steps && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsMouseHoveringRect(a, b)) {  // the mouse on an arrow
      const float x = ImGui::GetIO().MousePos.x;
      if (std::fabs(x - (b.x - st(23))) < st(16)) in.right = true;
      else if (std::fabs(x - (right - vw - st(14))) < st(16)) in.left = true;
    }
    if (g.Strip()) {
      if (in.left || in.right) preset_cursor_ = std::clamp(preset_cursor_ + (in.left ? -1 : 1), 0, int(g.row.options.size()) - 1);
      if (in.accept) GfxChoose(g, std::max(0, preset_cursor_));
    } else if (in.left || in.right) {
      GfxStep(g, in.left ? -1 : 1);
    }
  }

  // The settings' pages as one bar over the list and as wide as it is, LT and RT at its ends (TekRantGaming, 28 Dec 2026: larger,
  // and fitting its place). The tab that was asked for, or -1.
  int GfxPages(ImDrawList* d, const Stage& st, const Input& in, bool live) {
    const kit::Fonts& f = kit::GetFonts();
    constexpr int kPages = kTabCount - kTabGraphics;
    const ImVec2 a = st.P(288, 89), b = st.P(881, 127);
    const float my = (a.y + b.y) * 0.5f;
    ScenePanel(d, a, b, st.u, 214);
    int asked = -1;
    const float lt = GfxSign(nullptr, st, kit::Button::kLT, 0, my), rt = GfxSign(nullptr, st, kit::Button::kRT, 0, my);
    const auto pressed = [&](ImVec2 r0, ImVec2 r1) {
      const bool over = live && ImGui::IsMouseHoveringRect(r0, r1);
      if (over) d->AddRectFilled(r0, r1, IM_COL32(241, 234, 211, 26));
      return over && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    };
    const float x0 = a.x + st(18) + lt, x1 = b.x - st(18) - rt;
    const bool back = pressed(ImVec2(a.x + 1, a.y + 1), ImVec2(x0, b.y - 1)) || in.page_up, on_to = pressed(ImVec2(x1, a.y + 1), ImVec2(b.x - 1, b.y - 1)) || in.page_down;
    GfxSign(d, st, kit::Button::kLT, a.x + st(9), my), GfxSign(d, st, kit::Button::kRT, x1 + st(9), my);
    // Each page has the room of its name, and all of them the same air around it.
    std::string names[kPages];
    float size = st(26), all = 0;
    for (int i = 0; i < kPages; ++i) names[i] = Sentence(TR(kTabNames[kTabGraphics + i]));
    for (;; size *= 0.96f) {
      all = 0;
      for (const std::string& n : names) all += kit::TextWidth(f.ui, size, n);
      if (all + st(14) * float(kPages) <= x1 - x0 || size < st(11)) break;
    }
    const float air = std::max(0.0f, (x1 - x0 - all) / float(kPages));
    float x = x0;
    for (int i = 0; i < kPages; ++i) {
      const float w = kit::TextWidth(f.ui, size, names[i]) + air;
      const ImVec2 r0(x, a.y + 1), r1(x + w, b.y - 1);
      const bool on = kTabGraphics + i == tab_;
      if (on) d->AddRectFilled(r0, r1, IM_COL32(143, 179, 79, 56)), d->AddRectFilled(ImVec2(r0.x, r1.y - st(3.5f)), r1, kit::kGreenBright);
      else if (pressed(r0, r1)) asked = kTabGraphics + i;
      GfxText(d, f.ui, size, x + air * 0.5f, my, on ? kit::glass::kInk : kit::glass::kInk2, names[i]);
      x += w;
    }
    if (on_to) asked = tab_ + 1 < kTabCount ? tab_ + 1 : int(kTabGraphics);
    if (back) asked = tab_ > kTabGraphics ? tab_ - 1 : kTabCount - 1;
    return asked;
  }

  // Page::kSettings: this page in the place of Display and Graphics, list_pages.inc for all others and for the search.
  void SettingsPages(ImDrawList* d, ImGuiIO& io, Input in) {
    gfx_look_ = &GfxOwnLook();
    if (!GfxListOn()) return SettingsA1Page(d, io, in);
    const bool search = settings_typing_ || osk_.open || !settings_search_.empty();
    if (ListPagesOn() && sub_ == kSubNone) {
      if (search || (tab_ != kTabDisplay && tab_ != kTabGraphics)) return ListSettingsPage(d, io, in, search);
      gfx_from_search_ = false;
    }
    if (!search && gfx_from_search_) gfx_from_search_ = false, tab_ = kTabGraphics, row_ = 0, scroll_ = 0;
    if (search || sub_ != kSubNone || (tab_ != kTabDisplay && tab_ != kTabGraphics)) return SettingsA1Page(d, io, in);
    if (logged_page_ != "graphics settings") gfx_open_.clear(), gfx_hidden_ = false, gfx_scroll_ = scroll_, preset_cursor_ = -1, gfx_base_at_ = -100;
    tab_ = kTabGraphics;
    GraphicsListPage(d, io, in);
  }

  // Up and down, the jumps between the sections, and the open choices of a row.
  void GfxMove(Input& in, const std::vector<GfxRow>& rows) {
    const int count = int(rows.size());
    if (count == 0) {
      row_ = 0, gfx_open_.clear();
      return;
    }
    row_ = std::clamp(row_, 0, count - 1);
    if (gfx_open_.empty()) {
      if (in.up) row_ = (row_ + count - 1) % count;
      if (in.down) row_ = (row_ + 1) % count;
      if (!gfx_hidden_ && (in.prev_tab || in.next_tab)) {
        GfxJump(rows, GfxNextSection(rows, rows[size_t(row_)].section, in.next_tab ? 1 : -1));
      }
      return;
    }
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const GfxRow& g) { return g.Key() == gfx_open_ && g.Opens(); });
    if (it == rows.end()) {
      gfx_open_.clear();
      return;
    }
    row_ = int(it - rows.begin());
    gfx_pick_ = std::clamp(gfx_pick_ + (in.down ? 1 : 0) - (in.up ? 1 : 0), 0, int(it->row.options.size()) - 1);
    if (in.back || in.left) gfx_open_.clear(), in.back = in.left = false;
    in.right = in.x = in.y = in.prev_tab = in.next_tab = in.page_up = in.page_down = in.start = false;
  }
  void GfxJump(const std::vector<GfxRow>& rows, int section) {
    for (size_t i = 0; i < rows.size(); ++i)
      if (rows[i].section == section) {
        row_ = int(i), gfx_open_.clear(), gfx_by_wheel_ = false, gfx_to_head_ = true;
        return;
      }
  }

  void GraphicsListPage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("graphics settings");
    UpdateTick();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    if (!io.MouseDown[0]) slider_drag_ = -1;
#if defined(BF_DEV_TOOLS)
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
      REXLOG_INFO("BF settings: click at stage {:.0f} {:.0f}", (io.MousePos.x - st.ox) / st.u, (io.MousePos.y - st.oy) / st.u);
#endif
    if (!GfxWaits()) gfx_pending_.clear();
    struct Defer {
      bool& on;
      ~Defer() { on = false; }
    } defer{defer_graphics_};
    defer_graphics_ = GfxWaits();
    Input ask_in;
    const bool asks = leave_ask_ || restart_ask_ || gfx_defaults_ask_ || GfxKeepAsks();
    if (asks) std::swap(ask_in, in);
    const bool live = !asks;

    // ---- the rows, and where one is
    const std::vector<GfxRow> rows = GfxRows(settings_.Get("graphics_fine_tuning", "") == "1");
    const int count = int(rows.size());
    const int preset = CurrentGraphicsPreset();
    const std::string chosen = GfxChosen(), last = settings_.Get("graphics_preset", "");
    const std::string base = preset >= 0 ? GraphicsPresets()[size_t(preset)].name : GfxPresetAt(last) >= 0 ? last : chosen;
    GfxMeasure(base);
    const int changes = preset >= 0 ? 0 : std::max(1, GfxChanges(rows));
    const std::string back_to = preset < 0 ? base : base != chosen ? chosen : std::string();
    GfxMove(in, rows);
    const GfxRow& now = rows[size_t(row_)];
    const auto leave = [this](std::function<void()> then) {
      if (gfx_pending_.empty()) return then();
      leave_ask_ = true, leave_then_ = std::move(then), popup_row_ = 1;
    };

    // ---- the page away
    if (gfx_hidden_ && !InMatch() && !InPause()) gfx_hidden_ = false;  // the match ended meanwhile
    if (gfx_hidden_) {
      const bool strip = now.Strip();
      std::vector<Cue> cues = {{kit::Button::kY, TR("SHOW THE MENU")}, {kit::Button::kB, TR("BACK")}};
      if (strip) cues.insert(cues.begin(), {kit::Button::kA, TR("USE THIS PRESET")});
      Prompts(d, st, st.P(340, 662), cues, in, 15);
      if (strip && preset_cursor_ < 0) preset_cursor_ = GfxStripStart(now.row.index);
      if (in.y || in.back || (in.accept && !strip) || (live && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsMouseHoveringRect(st.P(340, 604), st.P(940, 646)))) gfx_hidden_ = false;
      GfxAlone(d, st, in, now);
      GfxQuestions(d, io, st, ask_in);
      return;
    }

    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    const bool restart = RestartPending();
    const bool open = !gfx_open_.empty();
    const bool match = InMatch() || InPause();  // before one there is no picture of the game to look at

    // ---- the prompts (first: a click on one is that button's press for the rest of the frame)
    std::vector<Cue> cues;
    if (open) {
      cues = {{kit::Button::kA, TR("CHOOSE")}, {kit::Button::kB, TR("CLOSE")}};
    } else {
      if (now.Can())
        cues.push_back({kit::Button::kA, now.Strip() ? TR("USE THIS PRESET") : now.Opens() ? TR("SHOW OPTIONS") : now.row.activate ? Upper(TR("Start")) : TR("CHANGE")});
      if (match) cues.push_back({kit::Button::kY, TR("HIDE THE MENU")});
      if (!back_to.empty()) cues.push_back({kit::Button::kX, GfxBackTo(back_to)});
      if (!gfx_pending_.empty()) cues.push_back({kit::Button::kStart, TRF("APPLY ({})", gfx_pending_.size()), "P", true});
      else if (restart) cues.push_back({kit::Button::kStart, TR("RESTART TO APPLY"), "P", true});
      cues.push_back({kit::Button::kB, TR("BACK")});
    }
    Input none;
    float ps = 15;
    while (ps > 9 && PromptsWidth(st, cues, ps) > st(kit::WatermarkOn() ? 880.0f : 1000.0f)) ps -= 0.5f;
    Prompts(d, st, st.P(43, 662), cues, live ? in : none, ps);
    MenuFoot(d, st);
    if (!live) in = {};

    // ---- the name of the page, the other pages, the preset
    const std::string title = Upper(TR("GRAPHICS"));
    const float cap = PanelCap(kit::GameFont::kHeadline, st(27), title, st(226));
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(st.P(43, 0).x, st.P(0, 108).y - cap * 0.5f), kit::kCream, title);
    const std::string mix = changes == 1 ? TRF("1 change from {}", TR(base)) : TRF("{} changes from {}", changes, TR(base));
    {
      const bool own = preset < 0, fits = !own && base == chosen;
      GfxBadge(d, st, own ? TRF("Custom: {}", mix) : fits ? TRF("{}: recommended for your PC", TR(base)) : TRF("Preset: {}", TR(base)), fits);
    }
    const int page = GfxPages(d, st, in, live && !open);

    // ---- the three parts
    const float y0 = 141, y1 = 648;
    int here = now.section;
    GfxList(d, io, st, in, rows, st.P(288, y0), st.P(881, y1), live, preset < 0 ? mix : std::string(), chosen, here);
    std::string gpu = ShortGpuName(ThisPcHardware().gpu_name);
    if (gpu.empty()) gpu = ShortGpuName(settings_.Get("nis_support_gpu", ""));
    if (const int mark = GfxMarks(d, st, st.P(43, y0), st.P(277, y1), here, rows, gpu); mark >= 0 && live) {
      GfxJump(rows, mark);
    }
    GfxPaper(d, st, rows[size_t(std::clamp(row_, 0, count - 1))], st.P(892, y0), st.P(1237, y1), base);

    // ---- what the other buttons do
    if (!live) {
      GfxQuestions(d, io, st, ask_in);
      return;
    }
    const bool keys = (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) || ImGui::IsKeyPressed(ImGuiKey_Slash, false);
    if (keys) {
      leave([this] { gfx_from_search_ = settings_typing_ = true, tab_ = ListPagesOn() ? kTabGraphics : kTabGameplay, row_ = 0, scroll_ = 0; });
    } else if (edit || in.view) {
      leave([this] { BeginAccount(false); });
    } else if (in.y && match) {
      gfx_hidden_ = true;
    } else if (in.x && !back_to.empty()) {
      if (const int to = GfxPresetAt(back_to); to >= 0) ApplyGraphicsPreset(size_t(to), " (back to the preset)"), preset_cursor_ = -1, gfx_base_at_ = -100;
    } else if (in.start && !gfx_pending_.empty()) {
      ApplyGraphicsPending();
    } else if (in.start && restart) {
      if (!InMatch()) return RestartForSettings("Settings");
      restart_ask_ = true, popup_row_ = 1;
    } else if (in.start && InPause()) {
      ClosePause("Start");
    } else if (page >= 0) {
      leave([this, page] { tab_ = page, row_ = 0, scroll_ = 0, sub_ = kSubNone; });
    } else if (in.back) {
      leave([this] { BackFromSettings(); });
    }
  }

  // The questions over the page. They have the input alone.
  void GfxQuestions(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    bool yes = false;
    if (GfxKeepAsks()) {
      const int left = std::max(1, int(std::ceil(gfx_keep_until_ - ImGui::GetTime())));
      if (!Question(d, io, st, TR("KEEP THESE SETTINGS?"), TRF("Your old settings come back by themselves. Seconds left: {}", left), TR("Go back"), TR("Keep it"), in, yes)) return;
      if (yes) {
        gfx_keep_until_ = -1;
        REXLOG_INFO("BF settings: GRAPHICS the new screen is kept");
      }
      if (!yes) GfxKeepBack("asked for");
    } else if (gfx_defaults_ask_) {
      const bool own = gfx_look_ == &GfxOwnLook();
      if (!Question(d, io, st, TR("RESTORE DEFAULTS?"), TR(own ? FindWords("Restore defaults")->say : kListDefaults), TR("Cancel"), TR("Restore"), in, yes)) return;
      gfx_defaults_ask_ = false;
      if (yes && own) GfxDefaults();
      else if (yes) list_restore_ = true;
    } else if (leave_ask_) {
      LeaveGraphicsQuestion(d, io, st, in);
    } else if (restart_ask_) {
      RestartQuestion(d, io, st, in);
    }
  }
  static const GfxWords* FindWords(std::string_view old) {
    for (const GfxWords& w : GfxTable())
      if (old == w.old) return &w;
    return &GfxTable().front();
  }

#include <bf/reborn/menu/list_pages.inc>  // every other settings page as such a list
