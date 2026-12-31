// The Benchmark pages (docs/BENCHMARK.md; the run itself is benchmark.cpp), included inside GameMenu (game_menu.cpp)
// after game_menu_home.inc. Two pages in the new UI's glass (docs/UI-REVAMP.md):
//   Benchmark   what to run (the full run or one section, 1 or 3 passes, Feature cost, the frame limit kept or not),
//               the scenes it plays and how long it takes, Start, and the last results
//   Results     the run's figures: the whole run's, each section's and scene's, the frame time graph, this PC, and a
//               comparison with an earlier run (faster, slower, or within the noise)
// Start hosts the benchmark's own match (a LAN match only this PC answers, 31 bots, unlisted, its server below normal
// priority), joins it, and the run takes it from there; when the run ends the match is left and the results shown.
// The player's settings are never changed: the frame limit and VSync are off only for the run (unless kept), set
// through their live switches, never saved.

  int bench_row_ = 0;
  int bench_run_ = 0;          // 0 the full run, then each section in Sections() order
  int bench_passes_ = 1;       // 1 or 3
  bool bench_features_ = true;
  bool bench_keep_limit_ = false;
  bool bench_loaded_ = false;  // the choices read from the settings file
  std::string bench_error_;
  bool bench_limit_taken_ = false, bench_vsync_taken_ = false;  // put back when the run ends
  bool bench_leaving_ = false;
  // The results page: the report shown, its folder and graph, and the one compared with.
  std::shared_ptr<const benchmark::Report> bench_report_, bench_compare_;
  fs::path bench_folder_;
  std::vector<float> bench_graph_;
  std::vector<fs::path> bench_saved_;
  int bench_compare_at_ = -1;  // into bench_saved_ (the report itself skipped); -1 none
  int bench_results_row_ = 0;
  std::string bench_note_;
  double bench_note_at_ = -100;
  static constexpr int kBenchRows = 6;  // run, passes, feature cost, frame limit, start, last results
  enum { kBenchRowRun, kBenchRowPasses, kBenchRowFeatures, kBenchRowLimit, kBenchRowStart, kBenchRowLast };

  std::vector<std::string> BenchRuns() {
    std::vector<std::string> runs = {""};  // the full run
    for (const std::string& s : benchmark::Sections()) runs.push_back(s);
    return runs;
  }
  static const char* BenchSectionTitle(const std::string& id) {
    return id.empty() ? N_("Full run") : id == "classic" ? N_("Classic") : id == "reborn" ? N_("Reborn Operations")
                                       : id == "settings" ? N_("Settings, Potato to Ultra")
                                       : id == "features" ? N_("Feature cost") : N_("Full run");
  }
  benchmark::Options BenchOptions() {
    benchmark::Options o;
    const std::vector<std::string> runs = BenchRuns();
    bench_run_ = std::clamp(bench_run_, 0, int(runs.size()) - 1);
    if (!runs[size_t(bench_run_)].empty()) o.sections = {runs[size_t(bench_run_)]};
    o.passes = bench_passes_ == 3 ? 3 : 1;
    o.features = bench_features_;
    o.keep_limit = bench_keep_limit_;
    return o;
  }
  void LoadBenchChoices() {
    if (bench_loaded_) return;
    bench_loaded_ = true;
    bench_run_ = std::atoi(settings_.Get("benchmark_run", "0").c_str());
    bench_passes_ = settings_.Get("benchmark_passes", "1") == "3" ? 3 : 1;
    // (benchmark_feature_cost since the 2 to 3 minute run, 17 Dec 2026: Feature cost off unless chosen again.)
    bench_features_ = settings_.Get("benchmark_feature_cost", "0") == "1";
    bench_keep_limit_ = settings_.Get("benchmark_keep_limit", "0") == "1";
  }
  void SaveBenchChoices() {
    settings_.values["benchmark_run"] = std::to_string(bench_run_);
    settings_.values["benchmark_passes"] = std::to_string(bench_passes_);
    settings_.values["benchmark_feature_cost"] = bench_features_ ? "1" : "0";
    settings_.values["benchmark_keep_limit"] = bench_keep_limit_ ? "1" : "0";
    settings_.Save();
  }

  void OpenBenchmark() {
    LoadBenchChoices();
    page_ = Page::kBenchmark, bench_row_ = kBenchRowStart, bench_error_.clear();
    bench_saved_ = benchmark::SavedReports(UserDir());
    REXLOG_INFO("BF menu: Benchmark ({} earlier reports)", bench_saved_.size());
  }

  // The picture as the run starts, for its report: the window's size, the graphics settings as saved, the frame limit.
  benchmark::Picture BenchPicture(const benchmark::Options& o) {
    benchmark::Picture p;
    const ImGuiIO& io = ImGui::GetIO();
    p.output_w = int(io.DisplaySize.x * std::max(1.0f, io.DisplayFramebufferScale.x));
    p.output_h = int(io.DisplaySize.y * std::max(1.0f, io.DisplayFramebufferScale.y));
    // D1101 (perf-ally, 17 Dec 2026): the renderer's live antialiasing (ApplyUpscaler makes it from bf_temporal and its
    // mode), not the saved one: with a temporal upscaler the saved line still said "fxaa" and the drawn size the
    // display's, so a report of FSR 3.1 Quality read "fxaa (quality), 1920x1080 rendered". A temporal upscaler's name
    // carries its mode (fsr_quality, dlss_performance, xess_ultra_quality_plus; dlaa and taa at the display's size),
    // and the drawn size is the display's over the mode's ratio (the renderer's Upscaler::Ratio).
    p.upscaler = rex::cvar::GetFlagByName("native_x_renderer_antialiasing");
    double ratio = 0.0;
    bool spatial = false;
    const auto mode_of = [&](const char* prefix) -> std::string {
      return p.upscaler.rfind(prefix, 0) == 0 ? p.upscaler.substr(std::strlen(prefix)) : std::string();
    };
    if (const std::string m = mode_of("xess_"); !m.empty()) {
      ratio = m == "ultra_quality_plus" ? 1.3 : m == "ultra_quality" ? 1.5 : m == "quality" ? 1.7
              : m == "balanced" ? 2.0 : m == "performance" ? 2.3 : m == "ultra_performance" ? 3.0 : 1.0;
    } else if (std::string f = mode_of("fsr_"), d = mode_of("dlss_"); !f.empty() || !d.empty()) {
      const std::string& m = f.empty() ? d : f;
      ratio = m == "quality" || m == "ultra_quality" || m == "ultra_quality_plus" ? 1.5 : m == "balanced" ? 1.7
              : m == "performance" ? 2.0 : m == "ultra_performance" ? 3.0 : 1.0;
    } else if (p.upscaler == "dlaa" || p.upscaler == "taa") {
      ratio = 1.0;
    } else {
      // No temporal upscaler: the spatial one's (AMD FSR 1, NVIDIA NIS) ratio, from the start.
      spatial = true;
      ratio = std::atof(Cvar("native_x_renderer_upscale_ratio").c_str());
      // Ours: another mode, or none, chosen since the renderer began waits for the next start. Until then it draws the
      // size it began with, and no upscaler works (D952). The report named the new mode and its size.
      const bool later = StartChanged("cvar.native_x_renderer_upscale_ratio");
      if (const std::string s = Cvar("native_x_renderer_scaling"); ratio > 1.0 && !s.empty() && s != "bilinear")
        p.upscaler += " + " + s + " (" + Cvar("bf_upscaler_mode") + (later ? ", after a restart)" : ")");
      else if (later) p.upscaler += " (no upscaler after a restart)";
      if (later) ratio = std::atof(started_with_["cvar.native_x_renderer_upscale_ratio"].c_str());
    }
    p.render_w = ratio > 1.0 ? int(p.output_w / ratio) : p.output_w;
    p.render_h = ratio > 1.0 ? int(p.output_h / ratio) : p.output_h;
    // D1704 (perf-ally-1218, 18 Dec 2026): with the spatial upscaler the renderer draws the game's 1280x720 scaled to
    // the output over the ratio but never below 720p (D157, DrawnSizeFor): a 1280x720 window at FSR 1 Quality is drawn
    // at 1280x720, and the report said "853x480 rendered".
    if (spatial) std::tie(p.render_w, p.render_h) = DrawnSizeFor(p.output_w, p.output_h, ratio);
    // Ours: a row changed after the preset was chosen makes it another picture, which the bare name hid.
    const int preset = CurrentGraphicsPreset();
    p.preset = settings_.Get("graphics_preset", "custom");
    if (preset >= 0) p.preset = GraphicsPresets()[size_t(preset)].name;
    else if (p.preset != "custom") p.preset += " (changed)";
    p.refresh_hz = ScreenRefresh();
    p.vsync = o.keep_limit && settings_.Get("vsync", "off") == "on";
    if (o.keep_limit) {
      const std::string fps = EffectiveFrameRate();
      p.cap_fps = fps == "unlimited" ? 0.0 : std::atof(fps.c_str());
      if (p.vsync && p.refresh_hz > 0 && (p.cap_fps <= 0 || p.cap_fps > p.refresh_hz)) p.cap_fps = p.refresh_hz;
    }
    // Every graphics setting as saved (the report's "settings": a comparison says when two runs' differ).
    for (const auto& [k, v] : settings_.values)
      if (k.rfind("cvar.native_x_renderer_", 0) == 0 || k.rfind("cvar.bf_temporal", 0) == 0 ||
          k.rfind("cvar.bf_render", 0) == 0 || k == "graphics_preset" || k == "vsync" || k == "frame_rate")
        p.settings[k] = v;
    // Ours: and each one that a preset sets. SMAA, the upscaler's mode, AO, GI and the detail distance were left out.
    for (const auto& [name, unused] : GraphicsPresets().front().settings)
      if (const auto s = settings_.values.find(std::string("cvar.") + name); s != settings_.values.end())
        p.settings[s->first] = s->second;
    return p;
  }

  // The benchmark's own match: a LAN match (its server answers the sign in, lan_backend.cpp) only this PC answers,
  // unlisted, on the map of the run's first scene. Joined by PrivateMatchTick, as Custom Match's.
  bool HostBenchmarkMatch(const benchmark::MatchRequest& m, std::string* why) {
    if (pm_hosting_) EndPrivateMatch();
    // The LAN backend's ports: the game's own (18241, 5 and 9 above), or the ones this run was started on.
    const char* moved = std::getenv("BF_BACKEND_PORTS");
    const int want = moved && std::atoi(moved) > 1023 ? std::atoi(moved) : 18241;
    const int port = bf1943::FreeLocalBackendPort();
    if (port != want) {
      if (why) *why = TR("Another program on this PC uses the network ports the benchmark needs (TCP 18241). Close "
                         "any server running on this PC and try again.");
      return false;
    }
    bf1943::PrivateMatchOptions o;
    o.maps = {m.map};
    o.upnp = false, o.lan = true, o.local = true, o.listed = false;
    o.lan_port = port == 18241 ? 0 : port;
    lan_switch_ = !pre_game_;  // ours, as HostPrivateMatch
    UseOwnBackend("127.0.0.1", o.lan_port);
    o.name = "Benchmark";
    o.tick = TickRate();
    o.size = m.size, o.bots = m.bots, o.event = m.event;
    o.tickets = 9999, o.time_limit = 0;  // no round ends during a run
    o.benchmark_dir = m.dir, o.below_normal = true, o.extra = m.extra;
    o.weather_system = o.day_night = m.weather_system;
    if (!bf1943::StartPrivateMatch(o, why)) return false;
    pm_tick_ = TickRate(), pm_pass_on_ = false, pm_lan_ = true;
    pm_editor_title_ = TR("Benchmark");
    pm_hosting_ = true, pm_joining_ = false, pm_started_at_ = ImGui::GetTime(), pm_read_at_ = -100;
    pm_status_ = {};
    pm_restarts_seen_ = 0, pm_rejoin_ = false;
    return true;
  }

  // The settings ladder (benchmark.cpp LadderScene): the graphics presets, Potato to Ultra, each with the settings of it
  // that apply at once. Left out: the upscalers, antialiasing, frame generation and HD textures (they apply at the next
  // start), and a temporal upscaler's "best" (never a cvar value).
  static std::vector<std::pair<std::string, std::vector<std::pair<std::string, std::string>>>> BenchLadder() {
    static const std::set<std::string> kAtStart = {"bf_temporal", "bf_temporal_mode", "bf_post_aa",
                                                   "native_x_renderer_scaling", "bf_upscaler_mode",
                                                   "native_x_renderer_frame_generation", "native_x_renderer_hd_textures"};
    std::vector<std::pair<std::string, std::vector<std::pair<std::string, std::string>>>> out;
    for (const GraphicsPreset& p : GraphicsPresets()) {
      auto& step = out.emplace_back(p.name, std::vector<std::pair<std::string, std::string>>{});
      for (const auto& [cvar, value] : p.settings)
        if (!kAtStart.count(cvar)) step.second.emplace_back(cvar, value);
    }
    return out;
  }

  void StartBenchmark(benchmark::Options o) {
    bench_error_.clear();
    if (o.ladder.empty()) o.ladder = BenchLadder();
    if (InMatch() || pm_hosting_) {
      bench_error_ = TR("Leave the match first: the benchmark plays in a match of its own.");
      return;
    }
    benchmark::MatchRequest m;
    std::string why;
    if (!benchmark::Begin(o, UserDir(), BenchPicture(o), &m, &why)) {
      bench_error_ = TR(why);
      return;
    }
    if (!HostBenchmarkMatch(m, &why)) {
      benchmark::Abort();
      bench_error_ = why;
      return;
    }
    // The frame limit and VSync off for the run (live, never saved), unless kept.
    if (!o.keep_limit) {
      bench_limit_taken_ = true;
      SetFrameRate(0);
      if (settings_.Get("vsync", "off") == "on") bench_vsync_taken_ = true, native_x_renderer::SetVsync(false);
    }
    bench_leaving_ = false;
    REXLOG_INFO("BF menu: the benchmark's match is starting");
  }

  // Classic: the original game's world and look (whatever the match's host keeps); Reborn Operations, the settings
  // ladder and Feature cost: the weather system and the day's clock, each shot's world asked of the match
  // (benchmark.cpp WorldTick).
  std::string bench_look_section_;
  void BenchApplySection(const std::string& section) {
    bench_look_section_ = section;
    look_classic_ = section == "classic";
    world::SetClassicWorld(look_classic_);
    ApplyLook(!look_classic_, !look_classic_,
              look_classic_ ? "the benchmark's Classic scenes" : "the benchmark's Reborn scenes");
  }

  void GiveBackFrameLimit() {
    if (bench_vsync_taken_) native_x_renderer::SetVsync(true);
    const bool taken = bench_limit_taken_ || bench_vsync_taken_;
    bench_limit_taken_ = bench_vsync_taken_ = false;
    if (taken) ApplyFrameRate();
  }

  // --bf_benchmark: the run started once, at the main menu with the game signed in.
  bool bench_cli_done_ = false;
  void BenchmarkCommandLine() {
    if (bench_cli_done_ || REXCVAR_GET(server)) return;
    const std::string what = REXCVAR_GET(bf_benchmark);
    if (what.empty()) return void(bench_cli_done_ = true);
    // At Home before the game runs (the match's backend is signed in to from the start), or at the main menu.
    // (Home with the game already running behind it, its shaders made at the start: as the main menu.)
    const bool menu = page_ == Page::kHome || page_ == Page::kMain;
    // (The game at its title, not signed in anywhere, is ready too: the match's own backend signs it in.)
    const bool ready = pre_game_ ? bool(start_game_) : MenuDriverStage() == 1 || MenuDriverStage() == 2;
    if (!open_ || !menu || !ready || pm_hosting_) {
      static double said = -100;
      if (ImGui::GetTime() - said > 10) {
        said = ImGui::GetTime();
        REXLOG_INFO("BF benchmark: the command line's run waits for the menu (page {}, stage {}, "
                                             "before the game {})", int(page_), MenuDriverStage(), pre_game_);
      }
      return;
    }
    bench_cli_done_ = true;
    benchmark::Options o;
    if (what != "full") o.sections = {what};
    o.passes = std::clamp(int(REXCVAR_GET(bf_benchmark_passes)), 1, 5);
    o.features = REXCVAR_GET(bf_benchmark_features);
    o.keep_limit = REXCVAR_GET(bf_benchmark_keep_limit);
    o.quit = REXCVAR_GET(bf_benchmark_quit);
    if (const std::string out = REXCVAR_GET(bf_benchmark_out); !out.empty()) o.out = out;
    REXLOG_INFO("BF benchmark: started from the command line ({}, {} pass{})", what, o.passes, o.passes == 1 ? "" : "es");
    LoadBenchChoices();
    page_ = Page::kBenchmark;
    StartBenchmark(o);
    if (!bench_error_.empty()) {
      REXLOG_WARN("BF benchmark: the command line's run did not start: {}", bench_error_);
      if (o.quit && quit_) quit_();
    }
  }

  // Every frame, the menu open or not: the run's timeline, the pause or a failed join ending it, the match left and
  // the results shown once it is over.
  void BenchmarkTick() {
    using benchmark::Phase;
    BenchmarkCommandLine();
    const Phase phase = benchmark::PhaseNow();
    if (phase == Phase::kIdle) {
      if (bench_limit_taken_ || bench_vsync_taken_) GiveBackFrameLimit();
      bench_look_section_.clear();
      return;
    }
    benchmark::Tick();
    // A scene of another section (its level loading): that section's look, as its servers play it.
    if (const std::string section = benchmark::SceneSection();
        InMatch() && pm_hosting_ && !section.empty() && section != bench_look_section_)
      BenchApplySection(section);
    const bool playing = phase == Phase::kLoading || phase == Phase::kSettling || phase == Phase::kMeasuring;
    ach_join_ = AchJoin::kNone;  // no achievements from the benchmark's match
    if (playing && open_ && page_ == Page::kPause) {
      REXLOG_INFO("BF benchmark: the pause was opened: the run ends");
      benchmark::Cancel("cancelled by the player");
    } else if (phase == Phase::kJoining && page_ == Page::kJoining && failed_) {
      benchmark::Cancel("its match could not be joined");
    }
    if (benchmark::PhaseNow() != Phase::kFinished) return;
    GiveBackFrameLimit();
    if (InMatch()) {
      if (!bench_leaving_) {
        bench_leaving_ = true;
        REXLOG_INFO("BF benchmark: the run is over: leaving its match");
        open_ = true;
        Leave();
      }
      return;
    }
    // Back on the main menu with the match ended (PrivateMatchTick ends it there): the results.
    if (page_ == Page::kJoining || page_ == Page::kLeaving || MenuDriverStage() != 2 || pm_hosting_) return;
    fs::path folder;
    std::shared_ptr<const benchmark::Report> report;
    if (!benchmark::TakeFinished(&folder, &report)) return;
    bench_leaving_ = false;
    if (FitOn()) return;  // ours: the preset test's are nobody's results (preset_test.inc)
    OpenBenchmarkResults(folder, report);
    bench_by_itself_ = true;  // ours
    if (benchmark::LastOptions().quit && quit_) {
      REXLOG_INFO("BF benchmark: the report is written: the game quits (--bf_benchmark_quit)");
      settings_.Save();
      quit_();
    }
  }

  // ours: results whose page never came up, because the game crashed or was closed on the way there (benchmark.h): shown
  // at the next start, as soon as the main menu stands with nothing over it (MenuPage).
  bool bench_unseen_asked_ = false, bench_late_ = false, bench_seen_ = true, bench_by_itself_ = false;
  double bench_opened_at_ = 0;
  void ShowUnseenResults() {
    if (bench_unseen_asked_ || !bench_cli_done_ || native_x_renderer::CardStands()) return;
    bench_unseen_asked_ = true;
    fs::path folder;
    std::shared_ptr<const benchmark::Report> report;
    if (!benchmark::TakeUnseen(UserDir(), &folder, &report)) return;
    REXLOG_INFO("BF benchmark: the results of {} have not been on the screen yet: shown now ({})", folder.filename().string(),
                report->complete ? "the whole run" : "the parts that were measured");
    OpenBenchmarkResults(folder, report);
    bench_late_ = bench_by_itself_ = true;
  }

  void OpenBenchmarkResults(const fs::path& folder, std::shared_ptr<const benchmark::Report> report) {
    open_ = true;
    bench_late_ = false, bench_seen_ = false, bench_by_itself_ = false, bench_opened_at_ = ImGui::GetTime();  // ours
    page_ = Page::kBenchmarkResults;
    bench_report_ = std::move(report), bench_folder_ = folder;
    bench_graph_ = benchmark::LoadGraph(folder, 560);
    bench_saved_ = benchmark::SavedReports(UserDir());
    bench_saved_.erase(std::remove(bench_saved_.begin(), bench_saved_.end(), folder), bench_saved_.end());
    bench_compare_.reset(), bench_compare_at_ = -1, bench_results_row_ = 0;
    // The newest earlier run of the same scenes, compared at once.
    for (size_t i = 0; i < bench_saved_.size(); ++i)
      if (auto r = benchmark::LoadReport(bench_saved_[i]); r && bench_report_ && r->sections == bench_report_->sections) {
        bench_compare_ = r, bench_compare_at_ = int(i);
        break;
      }
  }
  void NextBenchCompare() {
    bench_compare_.reset();
    for (size_t step = 0; step < bench_saved_.size(); ++step) {
      bench_compare_at_ = (bench_compare_at_ + 1) % int(bench_saved_.size() + 1);
      if (bench_compare_at_ == int(bench_saved_.size())) {  // none
        bench_compare_at_ = -1;
        return;
      }
      if (auto r = benchmark::LoadReport(bench_saved_[size_t(bench_compare_at_)])) {
        bench_compare_ = r;
        return;
      }
    }
    bench_compare_at_ = -1;
  }

  static std::string BenchMinutes(double seconds) {
    const int m = std::max(1, int(std::lround(seconds / 60.0)));
    return m == 1 ? std::string(TR("about 1 minute")) : TRF("about {} minutes", m);
  }
  static std::string Fps(double v) { return v > 0 ? fmt::format("{:.1f}", v) : std::string("-"); }

  // ---- the Benchmark page
  void BenchmarkPage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("benchmark");
    LoadBenchChoices();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    MenuChrome(d, io, st, status, online_ok);
    const bool starting = benchmark::PhaseNow() == benchmark::Phase::kJoining;
    // ---- the title block
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim,
                TR("MEASURE THIS PC \xC2\xB7 THE SAME SCRIPTED RUN EVERY TIME \xC2\xB7 YOUR OWN SETTINGS"), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, TR("BENCHMARK"));
    Prompts(d, st, st.P(48, 662),
            {{kit::Button::kA, bench_row_ == kBenchRowStart ? TR("START THE RUN") : TR("SELECT")},
             {kit::Button::kDpad, TR("CHANGE"), "Left"},
             {kit::Button::kB, TR("BACK")}},
            in, 15);
    MenuFoot(d, st);
    if (starting) {  // the match is being hosted: nothing to change
      kit::Glass(d, st.P(48, 170), st.P(1232, 610), st.u);
      kit::PixelText(d, f.ui_bold, st(22), st.P(80, 360), kit::glass::kInk, TR("Starting the benchmark's match..."));
      kit::PixelText(d, f.ui, st(14), st.P(80, 392), kit::glass::kInk2,
                     TR("The run starts by itself. B, Esc or Back cancels it at any time."));
      if (in.back) benchmark::Cancel("cancelled by the player before its match started");
      return;
    }
    const std::vector<std::string> runs = BenchRuns();
    const int n = kBenchRows - (bench_saved_.empty() ? 1 : 0);
    if (in.up) bench_row_ = (bench_row_ + n - 1) % n;
    if (in.down) bench_row_ = (bench_row_ + 1) % n;
    bench_row_ = std::clamp(bench_row_, 0, n - 1);
    int change = in.left ? -1 : in.right ? 1 : 0;
    bool press = in.accept;
    // ---- the choices, at the left
    const ImVec2 la = st.P(48, 170), lb = st.P(600, 610);
    kit::Glass(d, la, lb, st.u, kit::glass::kTintList);
    struct Row {
      const char* label;
      std::string value;
      const char* hint;
    };
    const Row rows[kBenchRows] = {
        {N_("RUN"), TR(BenchSectionTitle(runs[size_t(std::clamp(bench_run_, 0, int(runs.size()) - 1))])),
         N_("The full run plays every section. A section on its own is quicker.")},
        {N_("PASSES"), bench_passes_ == 3 ? std::string(TR("3, steadier figures")) : std::string(TR("1, quicker")),
         N_("Three passes give each figure as the middle of three runs, and say how far they spread.")},
        {N_("FEATURE COST"), bench_features_ ? std::string(TR("On")) : std::string(TR("Off")),
         N_("After the sections, each graphics feature is turned off and on again as the camera flies slowly over the "
            "island, to show what it costs on this PC.")},
        {N_("FRAME LIMIT AND VSYNC"), bench_keep_limit_ ? std::string(TR("Keep mine")) : std::string(TR("Off for the run")),
         N_("Off measures what this PC can do. Keep yours to measure the game as you play it. Your settings are not "
            "changed either way.")},
        {N_("START THE RUN"), "", N_("Starts a match of its own on this PC with 31 bots. B, Esc or Back cancels at any time.")},
        {N_("LAST RESULTS"), bench_saved_.empty() ? std::string() : bench_saved_.front().filename().string(),
         N_("The results of your last run.")},
    };
    float y = la.y + st(12);
    for (int i = 0; i < n; ++i) {
      const float h = i == kBenchRowStart ? st(64) : st(56);
      const ImVec2 a(la.x + st(8), y), b(lb.x - st(8), y + h);
      const bool sel = bench_row_ == i;
      const bool hover = ImGui::IsMouseHoveringRect(a, b);
      if (hover && io.MouseDelta.x + io.MouseDelta.y != 0) bench_row_ = i;
      if (i == kBenchRowStart) {
        const ImVec2 q0(a.x + st(8), a.y + st(8)), q1(a.x + st(250), b.y - st(8));
        if (kit::PrimaryButton(d, q0, q1, st.u, PromptStyle(), kit::Button::kA, KeyFor(kit::Button::kA), TR("START THE RUN"), 20))
          bench_row_ = i, press = true;
        const std::string est = BenchMinutes(benchmark::EstimateSeconds(BenchOptions()));
        kit::Spaced(d, f.typed, st(11), ImVec2(q1.x + st(16), (a.y + b.y) * 0.5f - st(7)), kit::glass::kInk2, est, 0);
        if (sel) d->AddRect(ImVec2(q0.x - st(3), q0.y - st(3)), ImVec2(q1.x + st(3), q1.y + st(3)), kit::glass::kInk, st(6), 0, st(2));
        y += h + st(6);
        continue;
      }
      if (sel) kit::SelectedRow(d, a, b, st.u);
      else if (hover) d->AddRectFilled(a, b, IM_COL32(255, 255, 255, 50), st(3));
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        bench_row_ = i;
        if (i == kBenchRowLast) press = true;
        else change = 1;
      }
      kit::Spaced(d, f.ui_bold, st(10), ImVec2(a.x + st(14), a.y + st(9)), kit::glass::kInk2, TR(rows[i].label), st(1.2f));
      const std::string value = i == kBenchRowLast ? TR("Open") + std::string("  \xC2\xB7  ") + rows[i].value
                                                   : "\xE2\x80\xB9  " + rows[i].value + "  \xE2\x80\xBA";
      kit::PixelText(d, f.ui_bold, st(17), ImVec2(a.x + st(14), a.y + st(25)), kit::glass::kInk, value.c_str());
      y += h + st(4);
    }
    // The chosen row's help, at the panel's foot; an error over it.
    {
      const float hy = lb.y - st(58);
      d->AddRectFilled(ImVec2(la.x + st(16), hy), ImVec2(lb.x - st(16), hy + std::max(1.0f, st(0.7f))), kit::glass::kRule);
      const std::string text = !bench_error_.empty() ? bench_error_ : std::string(TR(rows[bench_row_].hint));
      DrawWrapped(d, f.ui, st(12.5f), ImVec2(la.x + st(18), hy + st(9)), lb.x - la.x - st(36),
                  bench_error_.empty() ? kit::glass::kInk2 : kit::glass::kRed, text);
    }
    if (change != 0) {
      switch (bench_row_) {
        case kBenchRowRun: bench_run_ = (bench_run_ + int(runs.size()) + change) % int(runs.size()); break;
        case kBenchRowPasses: bench_passes_ = bench_passes_ == 3 ? 1 : 3; break;
        case kBenchRowFeatures: bench_features_ = !bench_features_; break;
        case kBenchRowLimit: bench_keep_limit_ = !bench_keep_limit_; break;
        default: break;
      }
      bench_error_.clear();
      SaveBenchChoices();
    }
    if (press) {
      if (bench_row_ == kBenchRowStart) StartBenchmark(BenchOptions());
      else if (bench_row_ == kBenchRowLast && !bench_saved_.empty()) {
        std::string why;
        if (auto r = benchmark::LoadReport(bench_saved_.front(), &why)) OpenBenchmarkResults(bench_saved_.front(), r);
        else bench_error_ = TR("That report could not be read.");
      } else if (bench_row_ < kBenchRowStart) {
        bench_row_ = std::min(bench_row_ + 1, int(kBenchRowStart));
      }
    }
    // ---- what it runs, at the right
    const ImVec2 ra = st.P(620, 170), rb = st.P(1232, 610);
    kit::Glass(d, ra, rb, st.u);
    kit::Spaced(d, f.ui_bold, st(10), ImVec2(ra.x + st(20), ra.y + st(16)), kit::glass::kInk2, TR("WHAT IT RUNS"), st(1.2f));
    const benchmark::Options o = BenchOptions();
    float ly = ra.y + st(40);
    std::string section;
    for (const benchmark::SceneInfo& s : benchmark::TimelineFor(o)) {
      const std::string secs = TRF("{} s measured", int(std::lround(s.seconds)));
      if (s.section != section) {
        section = s.section;
        kit::PixelText(d, f.ui_bold, st(15), ImVec2(ra.x + st(20), ly), kit::glass::kInk, TR(BenchSectionTitle(section)));
        if (section == "features" || section == "settings")  // one scene: its heading and its length, no scene line
          kit::PixelText(d, f.ui, st(12), ImVec2(rb.x - st(20) - kit::TextWidth(f.ui, st(12), secs), ly + st(3)),
                         kit::glass::kInk2, secs.c_str());
        ly += st(22);
      }
      if (s.section == "features" || s.section == "settings") continue;
      kit::PixelText(d, f.ui, st(14), ImVec2(ra.x + st(36), ly), kit::glass::kInk, TR(s.title.c_str()));
      kit::PixelText(d, f.ui, st(12), ImVec2(rb.x - st(20) - kit::TextWidth(f.ui, st(12), secs), ly + st(2)),
                     kit::glass::kInk2, secs.c_str());
      ly += st(20);
    }
    ly = std::max(ly + st(10), rb.y - st(118));
    d->AddRectFilled(ImVec2(ra.x + st(20), ly), ImVec2(rb.x - st(20), ly + std::max(1.0f, st(0.7f))), kit::glass::kRule);
    const std::string minutes = BenchMinutes(benchmark::EstimateSeconds(o));
    const std::string total = o.passes == 1 ? TRF("1 pass \xC2\xB7 {} in all, loading included", minutes)
                                            : TRF("{} passes \xC2\xB7 {} in all, loading included", o.passes, minutes);
    kit::PixelText(d, f.ui_bold, st(14), ImVec2(ra.x + st(20), ly + st(10)), kit::glass::kInk, total.c_str());
    DrawWrapped(d, f.ui, st(12.5f), ImVec2(ra.x + st(20), ly + st(34)), rb.x - ra.x - st(40), kit::glass::kInk2,
                TR("It runs at your own graphics settings. Close other programs first: anything else using the PC "
                   "lowers the figures, and the report says when it did. Nothing is uploaded."));
    if (in.back) BackToMenu(kRowBenchmark, 0);
  }

  // Text wrapped to `width` (words), line by line.
  void DrawWrapped(ImDrawList* d, ImFont* font, float size, ImVec2 at, float width, ImU32 col, const std::string& text) {
    std::string line, word;
    auto flush = [&] {
      kit::PixelText(d, font, size, at, col, line.c_str());
      at.y += size * 1.35f;
      line.clear();
    };
    for (size_t i = 0; i <= text.size(); ++i) {
      const char c = i < text.size() ? text[i] : ' ';
      if (c != ' ' && c != '\n') {
        word += c;
        continue;
      }
      const std::string tried = line.empty() ? word : line + " " + word;
      if (!line.empty() && kit::TextWidth(font, size, tried) > width) flush(), line = word;
      else line = tried;
      word.clear();
      if (c == '\n') flush();
    }
    if (!line.empty()) flush();
  }

  // ---- the Results page
  static const char* BenchVerdictText(benchmark::Verdict v) {
    switch (v) {
      case benchmark::Verdict::kFaster: return N_("faster");
      case benchmark::Verdict::kSlower: return N_("slower");
      case benchmark::Verdict::kWithinNoise: return N_("the same (within noise)");
      case benchmark::Verdict::kChanged: return N_("changed scene");
      case benchmark::Verdict::kBusy: return N_("PC was busy");
      default: return N_("not in both");
    }
  }
  static const char* BenchConfidenceText(benchmark::Confidence c) {
    switch (c) {
      case benchmark::Confidence::kHigh: return N_("High confidence");
      case benchmark::Confidence::kMedium: return N_("Medium confidence");
      case benchmark::Confidence::kLow: return N_("Low confidence: run it again on a quiet PC");
      default: return N_("One pass: choose 3 passes for steadier figures");
    }
  }
  static const char* BenchLimitText(const std::string& id) {
    return id == "gpu" ? N_("graphics card") : id == "cpu" ? N_("processor") : id == "capped" ? N_("frame limit") : "";
  }

  void BenchmarkResultsPage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("benchmark results");
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    MenuChrome(d, io, st, status, online_ok);
    if (!bench_report_) return BackToMenu(kRowBenchmark, 0);
    // ours: the page opened by itself. Escape, B or A of a player who could not wait are for the page before it: they closed
    // the results after a tenth of a second, or began the next run. For the first second none counts.
    if (native_x_renderer::CardStands()) bench_opened_at_ = ImGui::GetTime();  // the picture stands: nobody sees this page yet
    const bool settling = bench_by_itself_ && ImGui::GetTime() - bench_opened_at_ < 1;
    if (settling) in = Input{};
    if (!bench_seen_ && (ImGui::GetTime() - bench_opened_at_ > 2 || in.accept || in.back || in.x || in.y || in.view))
      bench_seen_ = true, benchmark::NoteSeen(bench_folder_);  // ours
    const benchmark::Report& r = *bench_report_;
    const benchmark::Summary* total = r.Find("total");
    if (total && total->median.average_fps <= 0) total = nullptr;  // a Feature cost run alone: no figures of its own
    // ---- the title block
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim,
                TRF("BENCHMARK \xC2\xB7 {} \xC2\xB7 VERSION {}", r.started, r.version), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream,
                  r.complete || bench_late_ ? TR("RESULTS") : TR("RESULTS \xC2\xB7 CANCELLED"));
    if (bench_late_)  // ours
      DrawWrapped(d, f.ui_bold, st(13), st.P(648, 112), st(580), kit::kCream,
                  r.complete ? TR("This benchmark was over, but the game ended before its results were shown. Here they are.")
                             : TR("The game ended in the middle of this benchmark. These are the parts it had measured."));
    Prompts(d, st, st.P(48, 662),
            {{kit::Button::kA, TR("RUN AGAIN")},
             {kit::Button::kX, TR("COMPARE WITH")},
             {kit::Button::kY, TR("OPEN FOLDER")},
             {kit::Button::kStart, TR("COPY SUMMARY")},
             {kit::Button::kB, TR("BACK")}},
            in, 15);
    if (settling) in = Input{};  // ours: nor a click
    MenuFoot(d, st);
    // ---- the four figures, along the top
    {
      const char* labels[4] = {N_("AVERAGE FPS"), N_("1% LOW"), N_("0.1% LOW"), N_("STUTTERS OVER 50 MS")};
      std::string values[4] = {"-", "-", "-", "-"};
      if (total) {
        values[0] = Fps(total->median.average_fps), values[1] = Fps(total->median.low1_fps);
        values[2] = Fps(total->median.low01_fps), values[3] = std::to_string(total->median.stutters);
      }
      for (int i = 0; i < 4; ++i) {
        const ImVec2 a = st.P(48 + i * 148.f, 170), b = st.P(48 + i * 148.f + 140, 246);
        kit::Glass(d, a, b, st.u);
        kit::Spaced(d, f.ui_bold, st(9), ImVec2(a.x + st(12), a.y + st(10)), kit::glass::kInk2, TR(labels[i]), st(1.1f));
        kit::PixelText(d, f.ui_bold, st(28), ImVec2(a.x + st(12), a.y + st(26)), kit::glass::kInk, values[i].c_str());
      }
      const std::string conf = total ? std::string(TR(BenchConfidenceText(total->confidence))) +
                                           (total->confidence != benchmark::Confidence::kOnePass
                                                ? fmt::format("  ({:.1f}%)", total->spread) : std::string())
                                     : std::string();
      DrawWrapped(d, f.ui, st(12.5f), st.P(648, 176), st(580), kit::kCream, conf);
      const bool busy = total && total->busy;
      if (busy)
        kit::PixelText(d, f.ui_bold, st(12.5f), st.P(648, 196), kit::film::kRedText,
                       TR("Other programs used the PC during the run: these figures are lower than it can do."));
      // D1005 (TekRantGaming's decision 1): advice only; the player's upscaler is never changed for them.
      // BF_BENCH_ADVICE_TEST=1 (tests): the line shown whatever the run measured, to check its place on the page.
      static const bool advice_test = std::getenv("BF_BENCH_ADVICE_TEST") != nullptr;
      if (advice_test || benchmark::AdviseUpscaler(r) == benchmark::UpscalerAdvice::kProcessorLimited)
        DrawWrapped(d, f.ui, st(12), st.P(648, busy ? 214 : 198), st(580), kit::kCream,
                    TR("Your processor, not your graphics card, set the frame rate in most scenes: the upscaler cannot "
                       "raise it on this PC and its own work costs a little. TAA or Off may run as fast."));
    }
    // ---- the scenes, at the left: each section and scene, its figures, and the comparison's
    const benchmark::Comparison cmp = bench_compare_ ? benchmark::Compare(*bench_compare_, r) : benchmark::Comparison{};
    const ImVec2 ta = st.P(48, 258), tb = st.P(760, 610);
    kit::Glass(d, ta, tb, st.u, kit::glass::kTintList);
    {
      const float cx[5] = {ta.x + st(250), ta.x + st(330), ta.x + st(410), ta.x + st(490), ta.x + st(570)};
      kit::Spaced(d, f.ui_bold, st(9), ImVec2(ta.x + st(16), ta.y + st(12)), kit::glass::kInk2, TR("SCENE"), st(1.1f));
      const char* heads[5] = {N_("AVG FPS"), N_("1% LOW"), N_("GPU MS"), N_("LIMITED BY"), bench_compare_ ? N_("CHANGE") : ""};
      for (int i = 0; i < 5; ++i)
        if (*heads[i]) kit::Spaced(d, f.ui_bold, st(9), ImVec2(cx[i], ta.y + st(12)), kit::glass::kInk2, TR(heads[i]), st(1.1f));
      std::vector<const benchmark::Summary*> list;
      // Sections and scenes; the settings ladder's presets in its scene's place (its one scene says nothing).
      for (const benchmark::Summary& s : r.summaries) {
        const auto dots = std::count(s.id.begin(), s.id.end(), '.');
        const bool ladder = s.id.rfind("settings.", 0) == 0;
        if (s.id != "total" && (ladder ? dots == 2 : dots <= 1)) list.push_back(&s);
      }
      // Then Feature cost: its heading and a row for each feature.
      const int scene_rows = int(list.size());
      const int rows = scene_rows + (r.features.empty() ? 0 : 1 + int(r.features.size()));
      if (in.up && rows) bench_results_row_ = (bench_results_row_ + rows - 1) % rows;
      if (in.down && rows) bench_results_row_ = (bench_results_row_ + 1) % rows;
      bench_results_row_ = rows ? std::clamp(bench_results_row_, 0, rows - 1) : 0;
      const int visible = 13;
      const int first = std::clamp(bench_results_row_ - visible / 2, 0, std::max(0, rows - visible));
      float y = ta.y + st(30);
      for (int i = first; i < rows && i < first + visible; ++i) {
        if (i >= scene_rows) {
          const ImVec2 a(ta.x + st(6), y), b(tb.x - st(6), y + st(24));
          if (i == bench_results_row_) kit::SelectedRow(d, a, b, st.u);
          if (i == scene_rows) {
            kit::PixelText(d, f.ui_bold, st(14), ImVec2(a.x + st(10), a.y + st(4)), kit::glass::kInk, TR("Feature cost"));
            kit::PixelText(d, f.ui_bold, st(9), ImVec2(cx[0], a.y + st(7)), kit::glass::kInk2,
                           TR("GPU MS IT ADDS \xC2\xB7 FPS OFF \xE2\x86\x92 ON"));
          } else {
            const benchmark::FeatureCost& fc = r.features[size_t(i - scene_rows - 1)];
            kit::PixelText(d, f.ui, st(14), ImVec2(a.x + st(24), a.y + st(4)), kit::glass::kInk, TR(fc.title.c_str()));
            if (fc.measured) {
              const double ms = fc.CostMs();
              // green only for a clear saving (fast clouds'); within 0.15 ms either way: the noise of 2-4 s measures
              const ImU32 col = ms > 0.15 ? kit::glass::kInk : ms < -0.3 ? kit::glass::kGreen : kit::glass::kInk2;
              kit::PixelText(d, f.ui, st(14), ImVec2(cx[0], a.y + st(4)), col, fmt::format("{:+.2f}", ms).c_str());
              kit::PixelText(d, f.ui, st(14), ImVec2(cx[1], a.y + st(4)), kit::glass::kInk2,
                             fmt::format("{:.0f} \xE2\x86\x92 {:.0f}", fc.off_fps, fc.on_fps).c_str());
            } else {
              const char* why = fc.why.rfind("applies", 0) == 0 ? N_("Applies at the next start: not measured")
                                                                : N_("Not offered on this PC");
              kit::PixelText(d, f.ui, st(13), ImVec2(cx[0], a.y + st(5)), kit::glass::kInk3, TR(why));
            }
          }
          y += st(25);
          continue;
        }
        const benchmark::Summary& s = *list[size_t(i)];
        const bool section = s.id.find('.') == std::string::npos;
        const ImVec2 a(ta.x + st(6), y), b(tb.x - st(6), y + st(24));
        if (i == bench_results_row_) kit::SelectedRow(d, a, b, st.u);
        ImFont* font = section ? f.ui_bold : f.ui;
        kit::PixelText(d, font, st(14), ImVec2(a.x + st(section ? 10 : 24), a.y + st(4)), kit::glass::kInk,
                       TR(s.title.c_str()));
        auto cell = [&](int c, const std::string& t, ImU32 col) {
          kit::PixelText(d, font, st(14), ImVec2(cx[c], a.y + st(4)), col, t.c_str());
        };
        cell(0, Fps(s.median.average_fps), kit::glass::kInk);
        cell(1, Fps(s.median.low1_fps), kit::glass::kInk);
        cell(2, s.gpu_frame_ms > 0 ? fmt::format("{:.2f}", s.gpu_frame_ms) : std::string("-"), kit::glass::kInk2);
        cell(3, TR(BenchLimitText(s.limit)), kit::glass::kInk2);
        for (const benchmark::CompareRow& row : cmp.rows) {
          if (row.id != s.id) continue;
          const bool plain = row.verdict != benchmark::Verdict::kFaster && row.verdict != benchmark::Verdict::kSlower;
          const ImU32 col = row.verdict == benchmark::Verdict::kFaster   ? kit::glass::kGreen
                            : row.verdict == benchmark::Verdict::kSlower ? kit::glass::kRed
                                                                         : kit::glass::kInk2;
          cell(4, plain && row.verdict != benchmark::Verdict::kWithinNoise ? std::string(TR(BenchVerdictText(row.verdict)))
                                                                           : fmt::format("{:+.1f}%", row.change), col);
        }
        y += st(25);
      }
    }
    // ---- the graph and this PC, at the right
    const ImVec2 ga = st.P(776, 258), gb = st.P(1232, 430);
    kit::Glass(d, ga, gb, st.u);
    kit::Spaced(d, f.ui_bold, st(9), ImVec2(ga.x + st(14), ga.y + st(10)), kit::glass::kInk2,
                TR("FRAME TIME, PASS 1 (THE SLOWEST FRAME IN EACH COLUMN)"), st(1.1f));
    {
      const ImVec2 pa(ga.x + st(14), ga.y + st(30)), pb(gb.x - st(14), gb.y - st(12));
      d->AddRectFilled(pa, pb, IM_COL32(255, 255, 255, 60), st(3));
      float top = 33.4f;
      for (float v : bench_graph_) top = std::max(top, std::min(v * 1.1f, 200.f));
      for (float line : {16.667f, 33.333f}) {
        if (line >= top) continue;
        const float ly = pb.y - (pb.y - pa.y) * line / top;
        d->AddLine(ImVec2(pa.x, ly), ImVec2(pb.x, ly), kit::glass::kRule, 1.0f);
        kit::PixelText(d, f.ui, st(9), ImVec2(pa.x + st(3), ly - st(11)), kit::glass::kInk3, line < 20 ? "60 FPS" : "30 FPS");
      }
      if (bench_graph_.size() > 1) {
        std::vector<ImVec2> pts;
        for (size_t i = 0; i < bench_graph_.size(); ++i)
          pts.push_back(ImVec2(pa.x + (pb.x - pa.x) * float(i) / float(bench_graph_.size() - 1),
                               pb.y - (pb.y - pa.y) * std::min(1.f, bench_graph_[i] / top)));
        d->AddPolyline(pts.data(), int(pts.size()), kit::glass::kGreen, 0, std::max(1.0f, st(1.1f)));
      }
    }
    const ImVec2 pa = st.P(776, 440), pb = st.P(1232, 610);
    kit::Glass(d, pa, pb, st.u);
    kit::Spaced(d, f.ui_bold, st(9), ImVec2(pa.x + st(14), pa.y + st(10)), kit::glass::kInk2, TR("THIS PC"), st(1.1f));
    {
      const std::string lines[5] = {
          r.cpu, r.gpu + (r.driver.empty() ? "" : " \xC2\xB7 " + TRF("driver {}", r.driver)),
          TRF("{} x {}", r.output_w, r.output_h) + " \xC2\xB7 " + r.api + " \xC2\xB7 " + TRF("preset {}", r.preset),
          TRF("Antialiasing and upscaling: {}", r.upscaler),
          r.cap_fps > 0 ? TRF("Frame limit {} FPS", int(r.cap_fps)) : std::string(TR("No frame limit, VSync off"))};
      float y = pa.y + st(30);
      for (const std::string& l : lines) {
        kit::PixelText(d, f.ui, st(13), ImVec2(pa.x + st(14), y), kit::glass::kInk, l.c_str());
        y += st(19);
      }
      const std::string with = bench_compare_ ? TRF("Compared with {} (version {})", bench_compare_->started,
                                                    bench_compare_->version)
                                              : std::string(bench_saved_.empty() ? TR("No earlier run to compare with")
                                                                                 : TR("X: compare with an earlier run"));
      kit::PixelText(d, f.ui_bold, st(12), ImVec2(pa.x + st(14), y + st(4)), kit::glass::kInk2, with.c_str());
      if (!cmp.warnings.empty())
        kit::PixelText(d, f.ui, st(11), ImVec2(pa.x + st(14), y + st(22)), kit::glass::kRed, TR(cmp.warnings.front().c_str()));
    }
    if (!bench_note_.empty() && ImGui::GetTime() - bench_note_at_ < 4)
      kit::PixelText(d, f.ui_bold, st(13), st.P(600, 640), kit::kCream, bench_note_.c_str());
    // ---- the buttons
    if (in.accept && !in.start) {  // (ours: Menu is A as well on this page)
      benchmark::Options o = benchmark::LastOptions();
      o.out.clear(), o.quit = false;
      page_ = Page::kBenchmark, bench_row_ = kBenchRowStart;
      StartBenchmark(o);
      return;
    }
    if (in.x) {
      NextBenchCompare();
      return;
    }
    if (in.y) {
      REXLOG_INFO("BF benchmark: the report's folder opened");
      if (const char* v = std::getenv("BF_DEV_NO_OPEN"); !(v && *v == '1')) {
#if defined(_WIN32)
        ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + (bench_folder_ / "results.txt").wstring() + L"\"").c_str(),
                      nullptr, SW_SHOWNORMAL);
#else
        OpenUrl(bench_folder_.string());
#endif
      }
      return;
    }
    if (in.view) return BeginAccount(false);  // ours: the soldier card's "Edit", as on the other pages
    if (in.start) {
      std::string text = benchmark::ToText(r);
      if (bench_compare_) text += "\n" + benchmark::CompareText(cmp, *bench_compare_, r);
      ImGui::SetClipboardText(text.c_str());
      bench_note_ = TR("The summary is on the clipboard."), bench_note_at_ = ImGui::GetTime();
      return;
    }
    if (in.back) BackToMenu(kRowBenchmark, 0);
  }
