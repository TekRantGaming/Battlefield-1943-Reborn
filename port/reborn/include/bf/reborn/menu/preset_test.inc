  // The settings that are right for this PC, tried out in the game (docs/r2d/plan-onboarding.md, part 6). The benchmark's battle
  // on Guadalcanal, 63 bots around one flag in rain at dusk, runs behind our loading pictures at the player's own size. One step
  // after another is put in and measured there. The highest step whose average is a fifth above 60 frames a second and whose worst
  // hundredth stays at 60 is taken, once it has shown so twice or more often (FitSays). The table that knows the graphics cards only says where to begin.
  //
  // A part of Reborn's menu class, after setup_page.inc. The match, its joining and leaving are the benchmark's own
  // (game_menu_benchmark.inc); its scene "fit" is one view that is held until fit_end().
  struct FitStep {
    int preset = 0;
    std::string mode;
  };
  enum class Fit { kOff, kWaits, kJoins, kMeasures, kLeaves };
  Fit fit_ = Fit::kOff;
  std::vector<FitStep> fit_steps_;
  std::vector<std::vector<std::pair<double, double>>> fit_got_;  // each step's measurements: the average, the worst hundredth
  int fit_at_ = 0, fit_proven_ = -1, fit_guess_ = 0;
  int fit_taken_ = 0, fit_again_ = 0, fit_looks_ = 0, fit_joins_ = 0;
  double fit_from_ = -1, fit_begun_at_ = 0, fit_since_ = 0;
  uint64_t fit_pipelines_ = 0;
  float fit_part_ = 0;            // how far, 0 to 1, never back
  bool fit_done_ = false;         // in this run of the program
  bool fit_looked_ = false;       // whether it is needed at this start
  double fit_measures_at_ = 0, fit_tick_at_ = 0, fit_away_ = 0;  // the measuring began; the last look; so long was the window not in front
  std::string fit_place_, fit_slot_;  // FitPlace of this search, and where its answer is kept
  double fit_pixels_ = 0;
  bool fit_own_rate_ = false;     // the limit of the frame rate is the player's own, and stays
  bool fit_below_ = false;        // not even the lowest step holds 60
  Page fit_back_to_ = Page::kHome;
  std::string fit_why_;
  size_t fit_truth_ = 0;          // BF_DEV_FIT=truth: every step again, after the answer
  double fit_slower_ = 1;         // BF_DEV_FIT=trials
  std::vector<std::pair<double, int>> fit_trials_;

  static constexpr double kFitSettle = 1.5, kFitMeasure = 3.5, kFitAverage = 72, kFitWorst = 60;

  bool FitOn() const { return fit_ != Fit::kOff; }
  static std::string FitAsked() {
#if defined(BF_DEV_TOOLS)
    // BF_DEV_FIT (tests): 1 as for a player; hold:<step> one step for 90 s; truth all steps three times after the answer;
    // trials:<slower>/<first step>,... all steps once, then the whole search once for each of these, as if the PC were slower.
    // A scripted run without it has no such test: hundreds of them begin with a new user folder.
    const char* v = std::getenv("BF_DEV_FIT");
    return v ? v : "";
#else
    return "";
#endif
  }
  static bool FitAllowed() { return !bf1943::EditorApp() && !bf::reborn::split_screen::second() && !SkipLauncher() && (!bf::reborn::scripted_run() || !FitAsked().empty()); }
  std::pair<int, int> FitSize() const {
    const ImGuiIO& io = ImGui::GetIO();
    return {int(std::lround(io.DisplaySize.x * std::max(1.0f, io.DisplayFramebufferScale.x))), int(std::lround(io.DisplaySize.y * std::max(1.0f, io.DisplayFramebufferScale.y)))};
  }
  // What an answer is for: the card, the processor, the size of the picture, and the test itself (the last number: a new one asks
  // everybody again, for presets or a game that have become faster or slower).
  std::string FitKey() const {
    const auto& hw = ThisPcHardware();
    return fmt::format("{}|{}|1", hw.gpu_name, hw.cpu_name);
  }
  // One answer with the cable in and one on battery: a line "<pixels>|<step's preset>|<its mode>|<frame rate>|<key>".
  static const char* FitSlot() { return bf::reborn::menu_scene::on_battery() ? "preset_test_battery" : "preset_test_cable"; }
  struct FitAnswer {
    double pixels = 0;
    int preset = -1;
    std::string mode, rate, key;
  };
  FitAnswer FitKept() {
    FitAnswer a;
    std::vector<std::string> parts;
    const std::string line = settings_.Get(FitSlot(), "");
    size_t from = 0;
    for (int i = 0; i < 4 && from != std::string::npos; ++i) {
      const size_t to = line.find('|', from);
      if (to == std::string::npos) return a;
      parts.push_back(line.substr(from, to - from)), from = to + 1;
    }
    a.pixels = std::atof(parts[0].c_str()), a.preset = std::atoi(parts[1].c_str()), a.mode = parts[2], a.rate = parts[3], a.key = line.substr(from);
    return a;
  }
  // A window that was drawn a little larger is the same picture still; another screen is not.
  // A preset, which sets the frame rate's limit too, unless that is the player's own.
  void FitApply(int preset, const char* why, const std::string& mode, bool own_rate) {
    const std::string rate = settings_.Get("frame_rate", "60");
    ApplyTier(preset, why, mode);
    if (!own_rate) return;
    settings_.values["frame_rate"] = rate;
    settings_.Save();
    ApplyFrameRate();
  }
  // What a preset sets, as it is now: two of these differ when somebody changed something between them.
  std::string FitPicture() {
    std::string s = settings_.Get("graphics_preset", "");
    if (!GraphicsPresets().empty())
      for (const auto& [name, value] : GraphicsPresets()[0].settings) s += fmt::format("|{}={}", std::string(name), Cvar(name));
    return s;
  }
  // A limit of the frame rate that is not the one the program had set.
  bool FitOwnRate() const {
    const std::string made = settings_.Get("auto_detect_fps", "");
    return first_own_rate_ || settings_.Get("frame_rate", "60") != (made.empty() ? "60" : made);  // (60: a new install's)
  }
  bool FitHolds(const FitAnswer& a) const {
    const auto [w, h] = FitSize();
    const double pixels = double(w) * double(h);
    return a.preset >= 0 && a.key == FitKey() && pixels < a.pixels * 1.15 && pixels > a.pixels * 0.6;
  }
  // Whether the settings are still those that a test or the table chose: what a player has set themselves stays.
  bool FitUntouched() {
    std::string made = settings_.Get("auto_detect_preset", "");
    if (made.empty()) {  // no Auto detect so far: what the table gave at the first start of an older version, or something else
      const auto [w, h] = FitSize();
      const int p = RecommendationAt(w, h, Cvar("native_x_renderer_fill_screen") != "false").preset;
      if (p >= 0 && p < int(GraphicsPresets().size())) made = GraphicsPresets()[size_t(p)].name;
    }
    for (int i = 0; i < int(GraphicsPresets().size()); ++i) {
      if (made != GraphicsPresets()[size_t(i)].name) continue;
      for (const auto& [name, value] : GraphicsPresets()[size_t(i)].settings) {
        const std::string n = name;
        if (n != "bf_temporal_mode" && n != "bf_upscaler_mode" && !PresetValueMatches(name, Cvar(name), value)) return false;
      }
      return true;
    }
    return false;
  }
  // At a start after the first one: whether there is no answer for this PC as it is now. One that is kept for the cable, or for
  // the battery, is put in when it is the other one's turn.
  bool FitWanted() {
    if (fit_looked_ || fit_done_ || fit_ != Fit::kOff || !FitAllowed()) return false;
    if (std::atoi(settings_.Get("preset_test_tries", "0").c_str()) >= 3) return false;  // it does not come to an end on this PC
    if (!FitUntouched()) return false;
    if (settings_.Get("preset_test", "") == "again") return true;
    const FitAnswer kept = FitKept();
    if (!FitHolds(kept)) return true;
    if (settings_.Get("preset_test", "") != FitSlot()) {
      const bool own = FitOwnRate();
      FitApply(kept.preset, bf::reborn::menu_scene::on_battery() ? "the answer for the battery" : "the answer for the cable", kept.mode, own);
      if (!own) {
        settings_.values["frame_rate"] = settings_.values["auto_detect_fps"] = kept.rate;
        ApplyFrameRate();
      }
      settings_.values["preset_test"] = FitSlot();
      settings_.Save();
    }
    fit_done_ = true;
    return false;
  }
  fs::path FitFolder() { return UserDir() / "cache" / "preset_test"; }
  // The program ended in the middle of the last test, and nobody had closed it: this start goes without one, a preset lower than the
  // table says, and tells why. The start after it tries again.
  bool FitBroke() {
    std::error_code ec;
    if (!fs::exists(FitFolder() / "unseen.txt", ec)) return false;
    benchmark::NoteSeen(FitFolder());
    const auto [w, h] = FitSize();
    const recommended::Recommendation rec = RecommendationAt(w, h, Cvar("native_x_renderer_fill_screen") != "false");
    FitApply(std::max(0, rec.preset - 1), "the last start ended in the middle of the test: one lower than the table's", rec.mode, FitOwnRate());
    settings_.Save();
    load_told_ = TR("The last start did not finish, so this one takes a little longer.");
    return fit_done_ = true;
  }
  // SETTINGS, Graphics: the row that asks for it again, for whoever has changed things and wants to be back.
  SettingRow FitRow() {
    SettingRow r{N_("Quality"), N_("Find the best settings again"),
                 TR("Tests your PC for about a minute and picks the best preset that stays above 60 FPS. This replaces your own graphics changes.")};
    r.activate = [this] {
      fit_done_ = false;
      settings_.values["preset_test_tries"] = "0";
      FitBegin("asked for in the settings", Page::kSettings);
    };
    if (MenuDriverStage() == 5 || pm_hosting_ || !FitAllowed()) r.disabled = true, r.note = TR("Leave the match first");
    return r;
  }

  void FitBegin(const char* why, Page back) {
    if (fit_ != Fit::kOff) return;
    const auto [w, h] = FitSize();
    const recommended::Recommendation rec = RecommendationAt(w, h, Cvar("native_x_renderer_fill_screen") != "false");
    fit_steps_.clear();
    const auto depth = [](const std::string& m) { return m == "performance" ? 0 : m == "balanced" ? 1 : 2; };
    static constexpr const char* kModes[] = {"performance", "balanced", "quality"};
    for (int m = 0; m < depth(rec.mode); ++m) fit_steps_.push_back({0, kModes[m]});
    const int first = int(fit_steps_.size());
    for (int p = 0; p < int(GraphicsPresets().size()); ++p) fit_steps_.push_back({p, rec.mode});
    for (int m = depth(rec.mode) + 1; m < 3; ++m) fit_steps_.push_back({int(GraphicsPresets().size()) - 1, kModes[m]});
    fit_guess_ = first + rec.preset;
#if defined(BF_DEV_TOOLS)
    if (const char* v = std::getenv("BF_DEV_FIT_GUESS"); v && *v) fit_guess_ = std::atoi(v);  // tests: a table that is wrong
    if (const std::string asked = FitAsked(); asked.rfind("hold:", 0) == 0) fit_guess_ = std::atoi(asked.c_str() + 5);
#endif
    fit_at_ = fit_guess_ = std::clamp(fit_guess_, 0, int(fit_steps_.size()) - 1);
    FitAnew();
    fit_proven_ = -1, fit_part_ = 0, fit_truth_ = 0, fit_slower_ = 1, fit_trials_.clear(), fit_why_ = why, fit_back_to_ = back;
    fit_own_rate_ = back != Page::kSettings && FitOwnRate();  // (the row in the settings sets everything)
    fit_ = Fit::kWaits, fit_begun_at_ = fit_since_ = ImGui::GetTime();
    settings_.values["auto_detect_gpu"] = "done";  // the 3 seconds of the card alone say nothing more, and would lie in the measurements
    settings_.values["preset_test"] = "again";  // what the next start finds if this one does not come to its end
    settings_.values["preset_test_tries"] = std::to_string(std::atoi(settings_.Get("preset_test_tries", "0").c_str()) + 1);
    settings_.Save();
    REXLOG_INFO("BF preset test: begins ({}), {} x {}, first {} at {} ({})", why, w, h, GraphicsPresets()[size_t(fit_steps_[size_t(fit_at_)].preset)].name,
                fit_steps_[size_t(fit_at_)].mode, rec.why);
  }
  std::string FitName(int step) const {
    const FitStep& s = fit_steps_[size_t(step)];
    return std::string(GraphicsPresets()[size_t(s.preset)].name) + " at " + s.mode;
  }
  // A step's settings into the renderer, not into the player's file.
  void FitPut(int step) {
    const FitStep& s = fit_steps_[size_t(step)];
    for (const auto& [name, value] : TierSettings(s.preset)) {
      const std::string n = name;
      if (n == "native_x_renderer_scaling" && std::string(value) == "fsr" && settings_.Get("nis_support", "") == "1" && Cvar(name) == "nis") continue;
      const std::string want = n == "bf_temporal_mode" || n == "bf_upscaler_mode" ? s.mode : PresetValue(name, value);
      if (rex::cvar::GetFlagByName(n) != want) rex::cvar::SetFlagByName(n, want);
    }
    ApplyUpscaler(false, settings_.Get("nis_support", ""));
  }

  // What a step's measurements say: the middle of the averages and of the worst hundredths, as parts of what they must be.
  std::pair<double, double> FitMiddle(int step) const {
    std::vector<double> a, w;
    for (const auto& [average, worst] : fit_got_[size_t(step)]) a.push_back(average / kFitAverage), w.push_back(worst / kFitWorst);
    const auto middle = [](std::vector<double>& v) {
      std::sort(v.begin(), v.end());
      const size_t n = v.size();
      return n == 0 ? 0 : n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2;
    };
    return {middle(a), middle(w)};
  }
  // What is known of a step: 1 it holds, 0 it does not, -1 not sure yet. The closer it is to the limit, the more often it is measured,
  // and the middle of its results counts: one hitch of the PC in 3.5 s once made a step fail that holds with a tenth to spare. So no
  // step fails for one bad worst hundredth, nor for two of which one was nearly good.
  int FitSays(int step) const {
    const auto& got = fit_got_[size_t(step)];
    if (got.empty()) return -1;
    const auto [a, w] = FitMiddle(step);
    const double m = std::min(a, w);
    if (got.size() >= 7) return m >= 1;
    if (got.size() == 1) return m >= 1.15 ? 1 : a < 0.85 ? 0 : -1;
    if (m >= 1.08) return 1;
    if (got.size() > 2) return m < 0.92 ? 0 : -1;
    double best = 0;
    for (const auto& [average, worst] : got) best = std::max(best, std::min(average / kFitAverage, worst / kFitWorst));
    return a < 0.92 || best < 0.92 ? 0 : -1;
  }
  // The next step after a measurement; false: the answer is there (fit_at_).
  // The rule was replayed with 359 real measurements (local/r2d/flows/fit_replay.py). More than 5% off the right step ended 8 of 100
  // searches with one measurement for each step, and 1 with this one.
  bool FitNext() {
    if (FitSays(fit_at_) < 0) return true;  // the same one again
    const int n = int(fit_steps_.size());
    int fails = n, holds = -1;
    for (int i = n - 1; i >= 0; --i)
      if (FitSays(i) == 0) fails = i;
    if (fails == 0) return fit_at_ = 0, fit_below_ = true, false;
    for (int i = 0; i < fails; ++i)
      if (FitSays(i) == 1) holds = i;
    if (holds < 0) return fit_at_ = fails - 1, true;
    if (holds + 1 < fails) return fit_at_ = holds + 1, true;
    if (fit_got_[size_t(holds)].size() < 2) return fit_at_ = holds, true;  // never on one measurement alone
    // The PC may have had a slow half minute just when the next higher step was measured: up to three looks at it, later.
    if (fails < n && fit_looks_ < 3) {
      const auto [a, w] = FitMiddle(fails);
      if (a > 0.9 && w > 0.8) return ++fit_looks_, fit_at_ = fails, true;
    }
    fit_at_ = holds;
    return false;
  }
  void FitMeasured(const std::vector<float>& frames) {
    double sum = 0;
    for (const float ms : frames) sum += ms;
    std::vector<float> sorted = frames;
    std::sort(sorted.begin(), sorted.end());
    const double average = (sum > 0 ? 1000.0 * double(frames.size()) / sum : 0) / fit_slower_;
    // (The time that 99 of 100 frames keep: one single hitch, a file read, says nothing about a preset.)
    const double worst = sorted.empty() ? 0 : 1000.0 / double(sorted[size_t(double(sorted.size() - 1) * 0.99)]) / fit_slower_;
    const bool holds = average >= kFitAverage && worst >= kFitWorst;
    ++fit_taken_;
    REXLOG_INFO("BF preset test: {}{}: {:.1f} frames a second, the worst hundredth {:.1f}: {}", fit_truth_ ? "truth " : "", FitName(fit_at_), average, worst,
                holds ? "holds" : "does not hold");
    const std::string asked = FitAsked();
    if (asked.rfind("hold:", 0) == 0) {
      if (fit_taken_ >= 18) FitLeave();
      return;
    }
    if (fit_truth_) {
      if (++fit_truth_ > (asked == "truth" ? 3 : 1) * fit_steps_.size()) {
        fit_truth_ = 0;
        return FitTrial();
      }
      fit_at_ = int((fit_truth_ - 1) % fit_steps_.size());
      return;
    }
    fit_got_[size_t(fit_at_)].emplace_back(average, worst);
    if (FitNext()) return;
    fit_proven_ = fit_at_;
    REXLOG_INFO("BF preset test: the answer is {}{} after {} measurements", FitName(fit_at_), fit_below_ ? ", which does not hold 60 either" : "", fit_taken_);
    if (asked == "truth" || (asked.rfind("trials:", 0) == 0 && fit_trials_.empty())) {
      for (size_t at = 7; asked != "truth" && at < asked.size(); at = std::min(asked.find(',', at), asked.size() - 1) + 1)
        fit_trials_.emplace_back(std::atof(asked.c_str() + at), std::atoi(asked.c_str() + asked.find('/', at) + 1));
      std::reverse(fit_trials_.begin(), fit_trials_.end());
      return fit_truth_ = 1, fit_at_ = 0, (void)0;
    }
    if (fit_slower_ != 1) return FitTrial();
    FitLeave();
  }
  // The search from its first step on, with nothing known.
  void FitAnew() {
    fit_got_.assign(fit_steps_.size(), {});
    fit_at_ = fit_guess_, fit_below_ = false, fit_taken_ = fit_again_ = fit_looks_ = 0, fit_from_ = -1;
  }
  // What all measurements of one search have to have in common: the cable or the battery, and the size of the picture.
  std::string FitPlace() const { return fmt::format("{}, {} x {}", FitSlot(), FitSize().first, FitSize().second); }
  void FitHere() { fit_place_ = FitPlace(), fit_slot_ = FitSlot(), fit_pixels_ = double(FitSize().first) * double(FitSize().second); }
  // Whether the player is in another window. A window that is minimised is held to 30 frames a second (bf_minimized_fps), and one
  // behind another gets less of the card: what is measured then says nothing about a preset.
  bool FitAway(double now) {
    bool away = !bf::reborn::menu_scene::window_in_front();
#if defined(BF_DEV_TOOLS)
    if (std::getenv("BF_DEV_FIT")) away = false;  // (a scripted run's window lies on a desktop that nobody sees)
    // BF_DEV_FIT_AWAY=<from>/<to> (tests): away for these seconds of the measuring, with the limit of a minimised window.
    static const char* const asked = std::getenv("BF_DEV_FIT_AWAY");
    if (asked && std::strchr(asked, '/')) {
      static bool was = false;
      const double t = now - fit_measures_at_;
      const bool is = t >= std::atof(asked) && t < std::atof(std::strchr(asked, '/') + 1);
      if (is != was) {
        was = is, SetFrameRate(is ? 30 : 0);
        REXLOG_INFO("BF preset test: a test's player is {}", is ? "away" : "back");
      }
      away |= is;
    }
#endif
    const double gap = now - std::exchange(fit_tick_at_, now);
    if (!away && gap < 1) return false;  // (a gap: the PC slept, or nothing was drawn)
    if (fit_from_ >= 0) REXLOG_INFO("BF preset test: {}: the window is not in front: once more when it is", FitName(fit_at_));
    fit_from_ = -1, fit_since_ += gap, fit_away_ += gap;
    return true;
  }
  void FitTrial() {
    if (fit_trials_.empty()) return FitLeave();
    fit_slower_ = fit_trials_.back().first, fit_at_ = fit_guess_ = std::clamp(fit_trials_.back().second, 0, int(fit_steps_.size()) - 1);
    fit_trials_.pop_back();
    FitAnew();
    REXLOG_INFO("BF preset test: a trial {} times slower, first {}", fit_slower_, FitName(fit_at_));
  }
  void FitLeave() {
    benchmark::FitEnd();
    fit_ = Fit::kLeaves, fit_since_ = ImGui::GetTime();
  }
  // Out of the match, or it never came to one: the answer is put in and kept.
  void FitFinish(const char* trouble) {
    const auto [w, h] = FitSize();
    if (fit_proven_ >= 0) {
      const FitStep& s = fit_steps_[size_t(fit_proven_)];
      FitApply(s.preset, "tried out in the battle", s.mode, fit_own_rate_);
      if (!fit_own_rate_) {
        if (!fit_below_) FitFrameRate();
        settings_.values["auto_detect_fps"] = settings_.Get("frame_rate", "");
      }
      settings_.values["preset_test"] = fit_slot_, settings_.values["preset_test_tries"] = "0";
      settings_.values[fit_slot_] = fmt::format("{:.0f}|{}|{}|{}|{}", fit_pixels_, s.preset, s.mode, settings_.Get("frame_rate", ""), FitKey());
    } else {
      // No answer: a preset lower than the table's, and the test again at the next start.
      const recommended::Recommendation rec = RecommendationAt(w, h, Cvar("native_x_renderer_fill_screen") != "false");
      FitApply(std::max(0, rec.preset - 1), "the test came to no answer: one lower than the table's", rec.mode, fit_own_rate_);
      REXLOG_WARN("BF preset test: no answer ({}): it is tried again at the next start", trouble);
    }
    settings_.Save();
    REXLOG_INFO("BF preset test: over after {:.1f} s, {}, {} frames a second at most", ImGui::GetTime() - fit_begun_at_, settings_.Get("graphics_preset", ""),
                settings_.Get("frame_rate", ""));
    fit_ = Fit::kOff, fit_done_ = true, fit_part_ = 1;
    open_ = true, page_ = fit_back_to_, row_ = 0;
    benchmark::NoteSeen(FitFolder());
    if (page_ == Page::kHome) {
      if (!pre_game_ && MenuDriverStage() == 2) page_ = Page::kMain;
      loading_ = Loading::kDue, load_base_ = load_bar_;
    }
  }
  // As many frames a second as the screen can show: the step has shown that it holds more than 60 where it is hardest.
  void FitFrameRate() {
    rex::ui::Window* window = window_ ? window_() : nullptr;
    const int refresh = int(std::lround(DesktopDisplayMode(std::atoi(settings_.Get("monitor", "0").c_str()), window).refresh));
    int best = 60;
    for (const std::string& r : OfferedRates())
      if (r != "unlimited" && std::atoi(r.c_str()) <= (refresh > 0 ? refresh + 1 : 61)) best = std::max(best, std::atoi(r.c_str()));
    settings_.values["frame_rate"] = std::to_string(best);
    ApplyFrameRate();
  }

  // Each frame, the menu open or not.
  void FitTick() {
    const double now = ImGui::GetTime();
    switch (fit_) {
      case Fit::kOff:
        // A later start, before anything of the main menu is seen, when the PC is another one. Not on the way back into a match.
        if (fit_looked_ || first_on_ || !open_ || (page_ != Page::kHome && page_ != Page::kMain)) return;
        if (!std::getenv("BF_RESTARTED") && !pm_hosting_ && !FitBroke() && FitWanted()) FitBegin("a start without an answer for this PC", Page::kHome);
        fit_looked_ = true;
        return;
      case Fit::kWaits: {
        fit_part_ = std::max(fit_part_, 0.05f * float(1 - std::exp(-(now - fit_since_) / 5)));
        const bool ready = pre_game_ ? bool(start_game_) : MenuDriverStage() == 1 || MenuDriverStage() == 2;
        if (now - fit_since_ > 60) return FitFinish("the game did not come to its menu");
        if (!ready || benchmark::PhaseNow() != benchmark::Phase::kIdle || pm_hosting_) return;
        benchmark::Options o;
        o.sections = {"fit"}, o.keep_limit = true, o.out = FitFolder();
        page_ = Page::kBenchmark;
        StartBenchmark(o);
        if (!bench_error_.empty()) return FitFinish(bench_error_.c_str());
        fit_ = Fit::kJoins, fit_since_ = now, fit_joins_ = 0, menu_error_.clear();
        // (The benchmark takes this file away when the program is closed as it should be, NoteClosed; FitFinish does at the end.)
        std::error_code ec;
        fs::create_directories(FitFolder(), ec);
        std::ofstream(FitFolder() / "unseen.txt") << "the preset test runs\n";
        return;
      }
      case Fit::kJoins:
        fit_part_ = std::max(fit_part_, 0.05f + 0.40f * float(1 - std::exp(-(now - fit_since_) / 14)));
        if (benchmark::PhaseNow() == benchmark::Phase::kFinished || benchmark::PhaseNow() == benchmark::Phase::kIdle) return void(fit_ = Fit::kLeaves);
        if (now - fit_since_ > 240) return benchmark::Cancel("the preset test: the battle does not begin"), void(fit_ = Fit::kLeaves);
        // Its server list gave no answer within its 2 s, as on a PC that has much to do: PrivateMatchTick joins once more.
        if (pm_joining_ && !menu_error_.empty() && page_ != Page::kJoining && fit_joins_ < 20) {
          if (MenuTime() - menu_error_at_ < 1) return;
          ++fit_joins_, pm_joining_ = false, menu_error_.clear();
          REXLOG_INFO("BF preset test: the match gave no answer: joined once more ({})", fit_joins_);
          return;
        }
        if (benchmark::FitTime() < 0) return;
        // The frame limit is off for the measurements alone (GiveBackFrameLimit puts it back).
        bench_limit_taken_ = true, SetFrameRate(0);
        if (settings_.Get("vsync", "off") == "on") bench_vsync_taken_ = true, native_x_renderer::SetVsync(false);
        fit_ = Fit::kMeasures, fit_since_ = fit_measures_at_ = fit_tick_at_ = now, fit_from_ = -1, fit_away_ = 0, FitHere();
        return;
      case Fit::kMeasures: {
        const double t = benchmark::FitTime();
        if (t < 0) return void(fit_ = Fit::kLeaves);  // the match is gone
        fit_part_ = std::max(fit_part_, 0.45f + 0.45f * float(1 - std::exp(-(now - fit_since_) / 12)));
        if (now - fit_since_ > 220 && fit_proven_ < 0 && FitAsked().rfind("hold:", 0) != 0) {
          REXLOG_WARN("BF preset test: 220 s without an answer");
          return FitLeave();
        }
        if (FitAway(now)) {
          if (fit_away_ < 300) return;
          REXLOG_WARN("BF preset test: nobody came back to the window");
          return FitLeave();
        }
        if (fit_place_ != FitPlace()) {
          FitHere();
          REXLOG_INFO("BF preset test: from the beginning: it is {} now", fit_place_);
          FitAnew(), fit_since_ = now;
        }
        if (fit_from_ < 0) {
          FitPut(fit_at_);
          fit_from_ = t + kFitSettle, fit_pipelines_ = 0;
          return;
        }
        const uint64_t made = native_x_renderer::GetDiagnosticsTotals().pipelines;
        if (t < fit_from_) return void(fit_pipelines_ = made);
        if (t < fit_from_ + kFitMeasure) return;
        // Pipelines that were built meanwhile took their time from the measurement: once more, they are there now.
        if (made - fit_pipelines_ > 4 && fit_again_ < 4) {
          ++fit_again_;
          REXLOG_INFO("BF preset test: {}: {} pipelines were built meanwhile: once more", FitName(fit_at_), made - fit_pipelines_);
          fit_from_ = t + 0.2, fit_pipelines_ = made;
          return;
        }
        fit_again_ = 0;
        const std::vector<float> frames = benchmark::FitFrames(fit_from_, fit_from_ + kFitMeasure);
        fit_from_ = -1;
        if (native_x_renderer::CardStands()) return;  // (hardly a frame in all that time: that is an answer too)
        return FitMeasured(frames);
      }
      case Fit::kLeaves:
        fit_part_ = std::max(fit_part_, 0.90f + 0.10f * float(1 - std::exp(-(now - fit_since_) / 4)));
        if (fit_below_ && now - fit_since_ < 7) return;  // it is said once, for long enough to be read
        if (benchmark::PhaseNow() == benchmark::Phase::kIdle && !pm_hosting_) FitFinish("the match ended before the answer");
        return;
    }
  }
  // Over everything while it runs: the pictures, still while a step is measured, and one line.
  std::string FitLine() const { return fit_below_ && fit_ == Fit::kLeaves ? TR("Your PC is below the minimum specs. We picked the fastest settings.") : TR("Choosing the best settings for your PC"); }
  void FitCover(ImDrawList* d, ImGuiIO& io) {
    Input none;
    // Another card comes while a preset settles in, never while its frames are measured: a change takes 1.3 s.
    load_hold_ = fit_ == Fit::kMeasures && !(fit_from_ >= 0 && fit_from_ - benchmark::FitTime() > 1.4);
    load_want_ = first_on_ ? FirstShare(1, fit_part_) : 0.75f * fit_part_;
    prep_steps_ = fit_back_to_ != Page::kSettings;
    LoadingPage(d, io, 1, none, FitLine());
    if (prep_steps_) PrepSteps(d, io, 2, fit_part_, "", fit_below_ && fit_ == Fit::kLeaves ? FitLine() : "", 1, load_hold_);
    load_hold_ = false;
  }
