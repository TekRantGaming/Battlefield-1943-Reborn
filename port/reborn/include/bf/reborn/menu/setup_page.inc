  // The first start (docs/r2d/first-start.md): boxes in the middle of the screen, one after the other. The language, the game's
  // files with the video that shows how to get them, the game being built from them, the soldier, voice chat. Then our loading
  // pictures: the shaders for this card, the preset tried out in a battle (preset_test.inc), the main menu. The shaders are begun
  // as soon as the game runs, behind the boxes. Nothing of the live beach is loaded or shown before the last of it
  // (MenuSceneTick waits for launcher_setup).
  //
  // A part of Reborn's menu class, after loading_page.inc. The page is Page::kSetup for all of it, so that nothing of the
  // launcher takes it for one of its own pages; a page of the settings that is opened from it comes back to it (FirstBack).
  // The name, its protection and the recovery code are Reborn's own (game_menu_account.inc, np_ and name_), drawn anew.

  enum class First { kLanguage, kWelcome, kBuild, kSoldier, kCode, kRecover, kVoice, kWait, kPictures, kOld, kCount };  // (kOld, the old stats, comes before kVoice)
  bool first_on_ = false;       // from the first sheet until the main menu
  First first_at_ = First::kLanguage, first_under_ = First::kLanguage;
  int first_row_[int(First::kCount)] = {};
  float first_lit_[12] = {};
  float first_cover_ = 1;       // how far the way from one box to the next is
  bool first_back_ = false;     // it goes back
  int first_col_ = 0, first_side_ = 6;  // the files' box has two columns: the one that is steered, and the row in the right one
  double first_came_at_ = -100;
  bool first_installs_ = false;  // the files are not there yet: the first sheet asks for them
  bool first_files_ = false;     // the player gave them: they are copied, or in use where they are
  bool first_due_ = false;       // the game's files are there, and it starts once the language is chosen
  bool first_game_ = false;      // the game was started behind the boxes
  double first_game_at_ = 0, first_built_at_ = -1;
  float first_build_ = 0;        // the bar of the box that builds
  bool prep_steps_ = false;      // the steps stand at the foot of the pictures (PrepSteps)
  bool first_ready_ = false;     // its graphics are built, those of every map
  bool first_maps_ = false;      // those of the menu are, and the count is that of the maps
  double first_maps_at_ = 0;     // since when
  uint32_t first_maps_from_ = 0;  // and how many there were then
  int first_whole_ = 0;          // pictures in a row for which the renderer said that nothing is left
  bool first_quit_ = false;      // the question whether to stop is up
  bool first_own_ = false, first_own_rate_ = false;  // the player has set the picture, or the frame rate's limit, on the way
  std::string first_picture_, first_rate_;           // what they were when the settings were opened
  bool first_away_ = false;      // a page of the settings, or the talk about the two ways to play, was opened from here
  bool first_browse_ = false;    // our own list of files instead of Windows' window: nobody can steer that with a controller
  std::string first_note_;       // what the first sheet has to say, when it is no error
  fs::path first_beside_;        // a package found beside the program
  std::shared_ptr<std::pair<std::atomic<bool>, fs::path>> first_look_;
  double first_since_ = 0, first_piece_at_ = 0;
  int first_piece_ = -1;
  double first_idle_at_ = 0;     // since when nothing was done on the last sheet although all is ready
  double first_left_ = 1e9;      // the seconds that are left, as last said: never more again

  static constexpr float kFirstFoot = 40;

  // ---- how it goes from one sheet to the next ----
  void FirstGo(First to, bool back = false) {
    if (to == first_at_) return;
    REXLOG_INFO("BF first start: {} after {}", FirstName(to), FirstName(first_at_));
    first_under_ = first_at_, first_at_ = to, first_back_ = back;
    first_cover_ = 0, first_came_at_ = ImGui::GetTime();
    std::fill(std::begin(first_lit_), std::end(first_lit_), 0.0f);
    settle_until_ = ImGui::GetTime() + 0.25;  // the press that led here does nothing here
    name_keys_ = false, capture_.clear();
    if (tutorial_open_) CloseTutorial("its sheet was left");
    if (to == First::kRecover) NpCodeTab(true), acct_message_.clear();
    else if (code_mode_) NpCodeTab(false);  // the name that was typed is back
    if (to == First::kSoldier) FirstSoldier();
    if (to == First::kOld) OldBegin();
    if (to == First::kPictures) load_bar_ = prep_bar_ = 0, prep_steps_ = prep_first_ = true;
    if (to == First::kWelcome) first_col_ = 0;
    if (to == First::kBuild) first_build_ = 0, first_built_at_ = -1;
    if (to == First::kVoice && !back) first_row_[int(to)] = settings_.Get("cvar.bf_voice_mode", "") == "push" ? 1 : 0;
  }
  static const char* FirstName(First f) {
    static constexpr const char* kNames[] = {"the language", "the game's files", "building the game", "the soldier", "the recovery code", "a code of before", "voice chat",
                                             "while you wait", "the pictures", "the old stats"};
    return kNames[int(f)];
  }
  int FirstPlace() const { return first_on_ ? 1 + int(first_at_) * 16 + first_row_[int(first_at_)] : 0; }  // for the menus' sounds
  // The voice's line for the sheet: those of the pages that asked the same before.
  std::string FirstVoice() const {
    if (!first_on_) return "";
    switch (first_at_) {
      case First::kWelcome: return "onboarding_first_screen_game_files";
      case First::kSoldier: return "onboarding_soldier_name";
      case First::kVoice: return "in_game_chat";
      default: return "";
    }
  }
  bool FirstTypes() const { return first_on_ && page_ == Page::kSetup && (first_at_ == First::kSoldier || first_at_ == First::kRecover || first_at_ == First::kOld); }

  // The first sheet that has no answer yet. `installs`: the game's files are not there.
  void FirstBegin(bool installs) {
    if (first_on_) return;
    first_on_ = true, first_installs_ = installs, first_files_ = !installs;
    page_ = Page::kSetup, open_ = true, setup_active_ = true, name_setup_ = true;
    first_since_ = first_piece_at_ = ImGui::GetTime(), first_piece_ = -1, first_left_ = 1e9;
    if (settings_.Get("language_chosen", "") != "1") lang::SetCurrent(lang::SystemLanguage());
    if (settings_.Get("launcher_setup", "") != "started") settings_.values["launcher_setup"] = "started", settings_.Save();
    if (rex::ui::Window* const window = window_ ? window_() : nullptr; window && !first_drop_.window) first_drop_.owner = this, first_drop_.window = window, window->AddListener(&first_drop_);
    const bool named = settings_.Get("player_name_chosen", "") == "1";
    first_at_ = settings_.Get("language_chosen", "") != "1" ? First::kLanguage
                : installs                                              ? First::kWelcome
                : !named                                                ? First::kSoldier
                : settings_.Get("cvar.bf_voice_mode", "").empty()       ? First::kVoice
                                                                        : First::kPictures;
#if defined(BF_DEV_TOOLS)
    // BF_DEV_FIRST=<number> (tests): this sheet at once, for its picture.
    if (const char* v = std::getenv("BF_DEV_FIRST"); v && *v) first_at_ = First(std::clamp(std::atoi(v), 0, int(First::kCount) - 1));
#endif
    first_under_ = first_at_, first_cover_ = 1, first_came_at_ = -100;
    first_row_[int(First::kLanguage)] = int(lang::Current());
    first_row_[int(First::kWelcome)] = 2;  // the package
    prep_steps_ = prep_first_ = first_at_ == First::kPictures, prep_bar_ = 0;
    if (first_at_ == First::kSoldier) FirstSoldier();
    if (first_at_ == First::kCode) np_card_ = 1;
    if (first_at_ == First::kRecover) BeginCodeMode(true);
    REXLOG_INFO("BF first start: begins with {}{}", FirstName(first_at_), installs ? ", the game's files are not there" : "");
    if (installs) FirstLook();
  }
  // Whether the package lies in the program's own folder: there and nowhere else, on a thread of its own.
  void FirstLook() {
    first_look_ = std::make_shared<std::pair<std::atomic<bool>, fs::path>>();
    fs::path dir = ExecutableDir();
#if defined(BF_DEV_TOOLS)
    if (const char* v = std::getenv("BF_DEV_FIRST_BESIDE"); v && *v) dir = v;  // tests: another folder for the program's
#endif
    std::thread([look = first_look_, dir] {
      std::error_code ec;
      fs::path found;
      if (fs::is_directory(dir / "5841097E", ec))
        if (const install::Source s = install::Inspect(dir / "5841097E"); s.ok) found = s.path;
      for (fs::directory_iterator it(dir, ec), end; !ec && found.empty() && it != end; it.increment(ec)) {
        std::error_code e;  // (a package has no ending, and is never small)
        if (!it->is_regular_file(e) || it->path().has_extension() || it->file_size(e) < (100u << 20) || e) continue;
        if (const install::Source s = install::Inspect(it->path()); s.ok) found = s.path;
      }
      look->second = found;
      look->first.store(true, std::memory_order_release);
    }).detach();
  }
  void FirstSoldier() {
    page_ = Page::kSetup, name_setup_ = true, setup_skip_ask_ = false;
    if (name_text_.empty()) {
      name_text_ = settings_.Get("player_name", "");
      // (Soldier and four digits is what a program without this sheet made up.)
      const bool made_up = name_text_.size() == 11 && name_text_.rfind("Soldier", 0) == 0;
      if (settings_.Get("player_name_chosen", "") != "1" && (made_up || name_text_.empty())) NameRandom();
      TagBegin(), NpBegin();
      first_row_[int(First::kSoldier)] = 4;  // with a name in the box one press is enough
    }
    name_error_.clear(), code_mode_ = false, tag_mode_ = false;
    if (!acct_busy_.load()) acct_message_.clear();
    if (settings_.Get("player_name_refused", "") == "1") name_error_ = TR("Your soldier name is not allowed. Choose a new one.");
  }
  // The name is in, with its code or without one (NpFinish): on to the old stats, or to voice chat.
  void FirstNamed() {
    np_pending_save_ = false, np_card_ = 0;
    if (page_ == Page::kSetup) FirstGo(OldOffered() ? First::kOld : First::kVoice);
  }

  // ---- the work behind the sheets ----
  void FirstTake(const fs::path& picked) {
    if (picked.empty() || first_files_) return;
    const install::Source source = install::Inspect(picked);
    first_note_.clear();
    if (!source.ok) return void(setup_error_ = source.error);
    setup_error_.clear();
    if (settings_.Get("language_chosen", "") != "1") ChooseLanguage(lang::Current(), "the first start");
    if (source.extracted) {
      settings_.values["game_dir"] = source.path.string();
      settings_.Save();
      setup_dir_ = source.path;
      first_files_ = true;
      REXLOG_INFO("BF first start: an unpacked game, used where it is");
      FirstGo(First::kBuild);
      return;
    }
    // Room for it, and a little more for what is made of it. The nearest folder that is there already tells the drive's.
    std::error_code ec;
    fs::path where = setup_dir_;
    while (!where.empty() && !fs::exists(where, ec) && where.has_parent_path() && where.parent_path() != where) where = where.parent_path();
    const uint64_t need = fs::file_size(source.path, ec);
    if (const fs::space_info room = fs::space(where, ec); !ec && room.available < need + (64u << 20)) {
      setup_error_ = TRF("{} MB are needed on this drive, {} MB are free.", (need >> 20) + 64, uint64_t(room.available) >> 20);
      return;
    }
    REXLOG_INFO("BF setup: installing {} ({}) into {}", source.path.filename().string(), source.name, setup_dir_.string());
    first_files_ = true;
    setup_progress_ = std::make_shared<install::Progress>();
    std::thread([progress = setup_progress_, package = source.path, dir = setup_dir_] { install::Extract(package, dir, *progress); }).detach();
    FirstGo(First::kBuild);
  }
  // The first box without an answer, once the game is there.
  First FirstNext() const {
    if (bf1943::EditorApp()) return First::kPictures;  // the map editor asks for no name
    return settings_.Get("player_name_chosen", "") != "1" ? First::kSoldier : settings_.Get("cvar.bf_voice_mode", "").empty() ? First::kVoice : First::kPictures;
  }
  // The launcher has the game's files (AfterIntro): the game starts, whichever box is up. Not before its language is known.
  void FirstStart() {
    if (first_at_ == First::kLanguage && settings_.Get("language_chosen", "") != "1") return void(first_due_ = true);
    first_due_ = false;
    const Page was = page_;
    if (PrepareShadersAtStart("behind the first start")) first_game_ = true, first_game_at_ = ImGui::GetTime();
    else FirstPrepared();
    page_ = was;
  }
  // The box that builds has nothing left to do: the files are in, the game runs, its shaders are read, and its own letters and
  // names are taken out (not waited for longer than some seconds, as OwnArtComes does).
  bool FirstRead() {
    const ShaderProgress p = first_game_ ? FirstPipelines() : ShaderProgress{};
    return first_ready_ || (p.loading && p.queued);
  }
  bool FirstArt() const {
    return kit::NoGameArt() || (kit::GameFontReady(kit::GameFont::kHeadline) && career::RankName(1) != TRF("Rank {}", 1)) ||
           (first_game_ && ImGui::GetTime() - first_game_at_ > kArtLongest);
  }
  // Each frame, whichever page is up: the copy's end, the game's start, its graphics.
  void FirstTick() {
    if (!first_on_) return;
#if defined(BF_DEV_TOOLS)
    // BF_DEV_FIRST_SHOW=1 (tests): every sheet for 3 s, one after the other, for their pictures.
    static const bool show = std::getenv("BF_DEV_FIRST_SHOW") != nullptr;
    static int shown = 0;
    if (const int at = int((ImGui::GetTime() - first_since_) / 3); show && at != shown && at <= int(First::kPictures)) shown = at, FirstGo(at < int(First::kPictures) ? First(at) : First::kOld);
#endif
    if (first_look_ && first_look_->first.load(std::memory_order_acquire)) {
      first_beside_ = first_look_->second, first_look_.reset();
      if (!first_beside_.empty() && first_row_[int(First::kWelcome)] == 2) first_row_[int(First::kWelcome)] = 1;
      if (!first_beside_.empty()) REXLOG_INFO("BF first start: a package lies beside the program: {}", first_beside_.filename().string());
    }
    if (setup_progress_ && setup_progress_->finished) {
      if (setup_progress_->failed) {
        std::lock_guard lock(setup_progress_->mutex);
        setup_error_ = setup_progress_->error;
      }
      const bool failed = setup_progress_->failed;
      setup_progress_.reset();
      if (failed) {  // the name and everything else stay: only the files are asked for again
        first_files_ = false;
        page_ = Page::kSetup, first_away_ = false;
        FirstGo(First::kWelcome, true);
      }
    }
    // (Not in the frame that shows the next sheet for the first time: the game's start takes a moment of this thread.)
    if (first_installs_ && first_files_ && !setup_progress_ && !first_game_ && setup_done_ && first_cover_ >= 1) {
      const Page was = page_;
      first_game_ = true, first_game_at_ = ImGui::GetTime();
      FinishSetup(setup_dir_);
      page_ = was, just_installed_ = false;
    }
    if (first_game_ && !first_ready_) FirstGraphics();
    if (first_at_ == First::kBuild && page_ == Page::kSetup && first_cover_ >= 1) {
      if (first_files_ && !setup_progress_ && first_game_ && FirstRead() && FirstArt()) {
        if (first_built_at_ < 0) first_built_at_ = ImGui::GetTime();
        if (ImGui::GetTime() - first_built_at_ > 1.2 && !first_quit_) FirstGo(FirstNext());  // (long enough to see that all is done)
      }
    }
    if (first_at_ == First::kOld || old_turn_) OldTurnTick();
    if (np_card_ == 1 && page_ == Page::kSetup && first_at_ != First::kCode) FirstGo(First::kCode);
    if (first_at_ == First::kRecover && !code_mode_ && page_ == Page::kSetup && !acct_busy_.load()) {
      if (NameProtected()) FirstNamed();
      else {  // the account is back and its name is not: another name, and why
        const std::string why = acct_message_;
        FirstGo(First::kSoldier, true);
        acct_message_ = why, acct_message_bad_ = true;
      }
    }
    if (setup_progress_ || !first_game_) first_idle_at_ = ImGui::GetTime();
    if (!first_picture_.empty() && page_ == Page::kSetup) {  // back from the settings
      first_own_ |= first_picture_ != FitPicture(), first_own_rate_ |= first_rate_ != settings_.Get("frame_rate", "");
      first_picture_.clear();
    }
    if (first_ready_ && page_ == Page::kSetup && first_at_ == First::kPictures && first_cover_ >= 1 && !FitOn()) {
      if (first_own_) REXLOG_INFO("BF preset test: not now, the player has set the picture themselves");
      if (!first_own_ && !fit_done_ && FitAllowed() && !FitBroke()) FitBegin("the first start", Page::kSetup);
      else FirstDone();
    }
  }
  // What Reborn's page of the shaders does each frame (ShadersPage), without the page.
  void FirstGraphics() {
    // The renderer says "finished" for the menu's few first, and 60 pictures later counts the maps' too (tell_storage in
    // bind_render.cpp). The preset is tried out in a battle, so all of them have to be there before it.
    constexpr int kWhole = 120;
    const ShaderProgress p = FirstPipelines();
    if (!p.finished) {
      if (p.queued && first_whole_ && !first_maps_) {
        first_maps_ = true, first_maps_at_ = ImGui::GetTime(), first_maps_from_ = p.done;
        REXLOG_INFO("BF first start: the menu's shaders are built, now those of the maps, {} of {}", p.done, p.queued);
      }
      return;
    }
    if (++first_whole_ < kWhole && !first_maps_) return;
    if (settings_.Get("shaders_prepared_for", "") != BfVersion()) {
      settings_.values["shaders_prepared_for"] = BfVersion();
      settings_.Save();
    }
    FirstPrepared();
  }
  ShaderProgress FirstPipelines() {
    ShaderProgress p;
#if defined(BF_DEV_TOOLS)
    // BF_DEV_FIRST_SHADERS=<seconds> (tests): the shaders as a slower PC builds them, from the game's start on.
    static const double slow = std::getenv("BF_DEV_FIRST_SHADERS") ? std::atof(std::getenv("BF_DEV_FIRST_SHADERS")) : 0;
    if (const double t = ImGui::GetTime() - first_game_at_ - 3; first_game_ && t < slow) {
      if (t > 0) p.loading = 1, first_maps_at_ = first_maps_ ? first_maps_at_ : ImGui::GetTime(), first_maps_ = true, p.queued = 5570, p.done = uint32_t(5570 * t / slow);
      return p;
    }
#endif
    if (shader_progress_) shader_progress_(&p.queued, &p.done, &p.loading, &p.finished);
    else p.finished = 1;
    if (shaders_wait_from_ >= 0) {  // until its renderer is there it says that nothing is left
      if (!REXCVAR_GET(native_x_renderer) || native_x_renderer::Renders() || ImGui::GetTime() - shaders_wait_from_ > 60) shaders_wait_from_ = -1;
      else p = {};
    }
    return p;
  }
  void FirstPrepared() {
    if (first_ready_) return;
    first_ready_ = first_game_ = true;
    REXLOG_INFO("BF first start: the game is ready {:.1f} s after the first sheet", ImGui::GetTime() - first_since_);
  }
  void FirstDone() {
    first_drop_.leave();
    settings_.values["launcher_setup"] = "done";
    settings_.values["last_version"] = BfVersion();  // nothing is new to somebody who has just come
    settings_.Save();
    first_on_ = setup_active_ = whats_new_pending_ = false;
    // The soldier took the old name after the game had signed in with the new one, and no battle since then signed it in anew.
    if (std::exchange(old_renamed_, false) && !fit_done_ && MenuDriverStage() > 0) bf1943::SignInOnlineAgain("the soldier has their old name");
    old_step_ = kOldEdit, old_name_.clear();
    page_ = !pre_game_ && MenuDriverStage() == 2 ? Page::kMain : Page::kHome, home_row_ = 0;
    loading_ = Loading::kDue, load_base_ = load_bar_;
    REXLOG_INFO("BF first start: done {:.1f} s after the first sheet", ImGui::GetTime() - first_since_);
  }

  // ---- how far it is ----
  // The three steps behind the pictures and the share of each, by the seconds that they took on our PC: the shaders, the settings
  // tried out (preset_test.inc), the beach.
  static constexpr double kFirstSeconds[] = {12, 45, 14};
  float FirstShare(int piece, double part) const {
    double before = 0, all = 0;
    for (int i = 0; i < int(std::size(kFirstSeconds)); ++i) {
      const double s = i == 1 && !FitAllowed() ? 0 : kFirstSeconds[i];
      all += s;
      if (i < piece) before += s;
      else if (i == piece) before += s * std::clamp(part, 0.0, 1.0);
    }
    return float(before / all);
  }
  struct FirstState {
    std::string words;
    float bar = 0;
    int at = 0;                // of the four steps at the foot (PrepSteps), and how far that one is
    float part = 0;
    std::string count, note;
  };
  FirstState FirstLine() {
    const double now = ImGui::GetTime();
    int piece = 1;
    double part = 0;
    FirstState s;
    s.at = !first_ready_ ? first_maps_ : fit_done_ || !FitAllowed() || first_own_ ? 3 : 2;
    if (!first_files_) return s;
    if (!first_ready_) {
      const ShaderProgress p = first_game_ ? FirstPipelines() : ShaderProgress{};
      piece = 0;
      // The first ones take the longest: with 4 threads 12% of them needed 22% of the time, 27% needed 44%, 64% needed 74%.
      if (first_maps_ && p.queued > first_maps_from_) part = std::pow(std::clamp((double(p.done) - first_maps_from_) / (p.queued - first_maps_from_), 0.0, 1.0), 0.7);
      if (first_maps_ && p.queued) s.count = TRF("{} of {}", p.done, p.queued);
      s.part = first_maps_ ? float(part) : first_game_ ? float(1 - std::exp(-(now - first_game_at_) / 6)) : 0.0f;
      if (first_maps_ && p.queued) s.words = TRF("Building shaders for your card, {} of {}", p.done, p.queued);
      else s.words = TR("Reading the game's shaders");
    } else {
      s.words = first_at_ == First::kPictures && page_ == Page::kSetup && (fit_done_ || !FitAllowed()) ? TR("Going ashore") : TR("Almost ready");
    }
    if (piece != first_piece_) first_piece_ = piece, first_piece_at_ = now;
    const double took = now - first_piece_at_;
    if (piece == 0 && now - first_maps_at_ > 5 && part > 0.05) {
      double left = (now - first_maps_at_) / part * (1 - part);
      for (int i = 1; i < int(std::size(kFirstSeconds)); ++i) left += kFirstSeconds[i];
      first_left_ = std::min(first_left_, std::ceil(left / 10) * 10);
      s.note = TRF("about {} seconds left", int(first_left_));
    }
    if (piece == 0 && took > 5 * kFirstSeconds[0]) s.words = TR("This is taking longer on your PC, but it is still working."), s.note = s.note.empty() ? s.words : s.words + " \xC2\xB7 " + s.note;
    if (!s.note.empty()) s.note = kit::Sentence(s.note);
    s.bar = FirstShare(piece, part);
    return s;
  }
  // A step's mark: 0 it comes, 1 it is at it, 2 done.
  static void StepMark(ImDrawList* d, const Stage& st, ImVec2 c, int how, bool still) {
    const float q = st(8);
    if (how == 2) {
      d->AddCircleFilled(c, q, kit::kGreen, 24);
      d->AddLine(ImVec2(c.x - q * 0.45f, c.y + q * 0.05f), ImVec2(c.x - q * 0.1f, c.y + q * 0.4f), IM_COL32(255, 255, 255, 255), st(2));
      d->AddLine(ImVec2(c.x - q * 0.1f, c.y + q * 0.4f), ImVec2(c.x + q * 0.5f, c.y - q * 0.35f), IM_COL32(255, 255, 255, 255), st(2));
      return;
    }
    d->AddCircle(c, q - st(1), how ? kit::kGold : IM_COL32(241, 234, 211, 90), 24, st(1.6f));
    if (how) d->AddCircleFilled(c, q * (still ? 0.45f : 0.38f + 0.14f * float(std::sin(ImGui::GetTime() * 4))), kit::kGold, 16);
  }
  // The foot of the loading pictures at a first start: the bar in four pieces with their names under them, like the steps into a
  // server (JoinScreen). `at`: which piece it is at, `part` of it; `count` stands at its right end, `note` under the row.
  void PrepSteps(ImDrawList* d, const ImGuiIO& io, int at, float part, const std::string& count, const std::string& note, float alpha = 1, bool still = false) {
    if (alpha <= 0) return;
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const int first = d->VtxBuffer.Size;
    const std::string names[] = {TR("Reading the game"), TR("Building shaders"), TR("Choosing your settings"), TR("Finalizing")};
    constexpr int n = int(std::size(names));
    prep_bar_ += (std::max(prep_bar_, float(at) + std::clamp(part, 0.0f, 1.0f)) - prep_bar_) * std::min(1.0f, io.DeltaTime * 6);
    const float x = st.P(48, 0).x, right = st.P(1232, 0).x, gap = st(8), each = (right - x - gap * float(n - 1)) / float(n), y0 = st.P(0, 658).y, y1 = st.P(0, 661).y;
    for (int i = 0; i < n; ++i) {
      const float a = x + (each + gap) * float(i), b = a + each, full = std::clamp(prep_bar_ - float(i), 0.0f, 1.0f);
      d->AddRectFilled(ImVec2(a, y0), ImVec2(b, y1), IM_COL32(241, 234, 211, 52), st(1.5f));
      if (full > 0.005f) d->AddRectFilled(ImVec2(a, y0), ImVec2(a + each * full, y1), kit::kGold, st(1.5f));
      if (i == at && !still && full < 1) {  // a light runs along what is left of it
        const float t = float(std::fmod(ImGui::GetTime(), 1.7) / 1.7), w = each * 0.34f, c = a - w + (each + 2 * w) * t, m0 = std::max(a + each * full, c - w * 0.5f), m1 = std::min(b, c + w * 0.5f);
        if (m1 > m0) {
          const float mid = std::clamp(c, m0, m1);
          const ImU32 no = Faded(kit::kGold, 0), lit = Faded(kit::kGold, 0.75f);
          d->AddRectFilledMultiColor(ImVec2(m0, y0), ImVec2(mid, y1), no, lit, lit, no);
          d->AddRectFilledMultiColor(ImVec2(mid, y0), ImVec2(m1, y1), lit, no, no, lit);
        }
      }
      const float cw = i == at && !count.empty() ? kit::TextWidth(f.typed, st(13), count) : 0, room = each - (cw > 0 ? cw + st(22) : 0);
      float size = st(13);
      while (size > st(8) && kit::SpacedWidth(f.typed, size, names[i], st(0.4f)) > room) size -= st(0.5f);
      kit::Spaced(d, f.typed, size, ImVec2(a, st.P(0, 673).y), i < at ? IM_COL32(241, 234, 211, 150) : i == at ? IM_COL32(255, 246, 222, 255) : IM_COL32(241, 234, 211, 95), names[i], st(0.4f));
      if (cw > 0) kit::PixelText(d, f.typed, st(13), ImVec2(b - cw - st(12), st.P(0, 673).y), kit::kGold, count.c_str());
    }
    if (!note.empty()) kit::PixelText(d, f.typed, NpFit(f.typed, st(12.5f), note, right - x), ImVec2(x, st.P(0, 694).y), IM_COL32(241, 234, 211, 170), note.c_str());
    if (prep_first_) SetupNotice(d, st);
    FadeFrom(d, first, alpha);
  }
  float prep_bar_ = 0;
  bool prep_first_ = false;  // it is a first start, and not another card in a PC that has the game: only that one takes so long
  // Text in lines of `room`, each in the middle of `at`.x.
  static void Centred(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const std::string& text, float room) {
    const char *p = text.c_str(), *const end = p + text.size();
    while (p < end) {
      const char* q = f->CalcWordWrapPosition(size, p, end, room);
      if (q <= p) q = end;
      const std::string line(p, q);
      kit::Wrapped(d, f, size, ImVec2(at.x - f->CalcTextSizeA(size, FLT_MAX, 0, line.c_str()).x * 0.5f, at.y), col, line, 0);
      at.y += size;
      for (p = q; p < end && *p == ' ';) ++p;
    }
  }
  // At the top, in one row with the logo, through all of it: why this start takes so long, and that the next ones do not. No box:
  // the letters stand on the shade of the picture's upper edge, a little deeper than without them.
  static void SetupNotice(ImDrawList* d, const Stage& st) {
    const kit::Fonts& f = kit::GetFonts();
    const std::string title = TR("SETTING UP YOUR GAME"), text = TR("The first start takes longer while the game is set up for your PC. After this, it starts much faster.");
    const float x = st.P(640, 0).x, room = st(630), size = st(18.5f);
    float cap = st(31);
    if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, title); w > room) cap *= room / w;
    const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, title), y = st.P(0, 32).y;
    for (const float off : {2.5f, 0.0f}) kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x - w * 0.5f + st(off * 0.6f), y + st(off)), off > 0 ? IM_COL32(0, 0, 0, 170) : kit::kCream, title);
    for (const float off : {1.3f, 0.0f}) Centred(d, f.ui, size, ImVec2(x + st(off * 0.6f), y + cap + st(11 + off)), off > 0 ? IM_COL32(0, 0, 0, 190) : IM_COL32(241, 234, 211, 240), text, room);
  }

  // ---- what a sheet is made of ----
  struct FirstItem {
    enum Kind { kRow, kBox, kCells, kHead, kText, kWarn, kPaper, kVideo, kCard } kind = kRow;
    int id = -1;  // of a row or a box
    std::string name, line, side;
    int mark = -1;    // 0 and 1: a box to tick; 2 and 3: a switch; 4 and 5: one of several; of kWarn, 1: good news
    bool on = true;   // may be chosen
    bool bad = false;
    kit::Button glyph = kit::Button::kA;  // of `side`
  };
  static bool FirstTakes(const FirstItem& i) { return (i.kind == FirstItem::kRow || i.kind == FirstItem::kBox || i.kind == FirstItem::kCells || i.kind == FirstItem::kVideo) && i.on; }
  static float FirstLineSize(const Stage& st, float k) { return st(std::clamp(12.5f * k, 12.0f, 15.5f)); }
  static float FirstTextSize(const Stage& st, float k) { return st(std::clamp(13.5f * k, 12.0f, 16.5f)); }
  // The paper under a card or a row that is chosen. A large one of Reborn's (kit::Card) gets the season's snow on its edge.
  void FirstPaper(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, float e, bool ring) {
    if (e <= 0) return;
    if (b.y - a.y < st(80)) return PanelPaper(d, st, a, b, e, ring);
    const int first = d->VtxBuffer.Size;
    kit::PaperArt(d, a, b);
    d->AddRectFilled(a, ImVec2(a.x + st(4.7f), b.y), kit::kStamp, st(2), ImDrawFlags_RoundCornersLeft);
    if (ring) d->AddRect(ImVec2(a.x - st(2), a.y - st(2)), ImVec2(b.x + st(2), b.y + st(2)), kit::kGreenBright, st(3.5f), 0, st(1.8f));
    FadeFrom(d, first, e);
  }
  float FirstHeight(const Stage& st, const FirstItem& t, float w, float k) {
    const kit::Fonts& f = kit::GetFonts();
    const float text = FirstTextSize(st, k), line = FirstLineSize(st, k);
    switch (t.kind) {
      case FirstItem::kRow: return st(38) * k + (t.line.empty() ? st(4) : kit::WrappedHeight(kit::BodyFont(), line, t.line, w - st(t.mark >= 0 ? 74 : 34)));
      case FirstItem::kBox: return st(20) + st(42) * k + (t.line.empty() ? st(6) : st(4) + kit::WrappedHeight(kit::BodyFont(), line, t.line, w - st(20)) + st(6) * k);
      case FirstItem::kCells: return st(56) * k + (t.line.empty() ? 0 : kit::WrappedHeight(kit::BodyFont(), line, t.line, w - st(20)) + st(8) * k);
      case FirstItem::kHead: return st(28) * k;
      case FirstItem::kText: return kit::WrappedHeight(kit::BodyFont(), text, t.line, w - st(20)) + st(10) * k;
      case FirstItem::kWarn: return st(32) * k + kit::WrappedHeight(kit::BodyFont(), line, t.line, w - st(36));
      case FirstItem::kPaper: return st(58) * k;
      case FirstItem::kVideo: return st(112) * k;
      case FirstItem::kCard: return st(118);
    }
    (void)f;
    return 0;
  }
  // Draws them from `a` down to `b` and moves over them. Gives the id that was pressed, or -1. `col`: of a box with two columns.
  int FirstItems(ImDrawList* d, const ImGuiIO& io, const Stage& st, First sheet, const std::vector<FirstItem>& items, ImVec2 a, ImVec2 b, bool live, Input& in, int col = -1) {
    const kit::Fonts& f = kit::GetFonts();
    int& row = col == 1 ? first_side_ : first_row_[int(sheet)];
    const bool steered = col < 0 || first_col_ == col;
    std::vector<int> may;
    for (const FirstItem& t : items)
      if (FirstTakes(t)) may.push_back(t.id);
    if (!may.empty() && std::find(may.begin(), may.end(), row) == may.end()) row = may.front();
    if (live && steered && !may.empty() && (in.up || in.down)) {
      const int n = int(may.size()), at = int(std::find(may.begin(), may.end(), row) - may.begin());
      row = may[size_t((at + (in.down ? 1 : n - 1)) % n)];
    }
    const float w = b.x - a.x;
    float k = 1.36f, all = 0;
    for (; k > 0.6f; k -= 0.04f) {  // a long translation: closer together, the words no smaller than they may be
      all = 0;
      for (const FirstItem& t : items) all += FirstHeight(st, t, w, k);
      if (all <= b.y - a.y) break;
    }
    const float line = FirstLineSize(st, k);
    const float age = float(ImGui::GetTime() - first_came_at_);
    float y = a.y;
    int pressed = -1, clicked = -1, n = 0;
    for (const FirstItem& t : items) {
      const float h = FirstHeight(st, t, w, k), c = PanelEase((age - 0.10f - 0.035f * float(n++)) / 0.30f);
      const int first = d->VtxBuffer.Size;
      const float x = a.x - st(50) * (1 - c);
      const ImVec2 r0(x, y), r1(x + w, y + h - st(2));
      if (FirstTakes(t) && live && PanelMouse(io, r0, r1, true, t.id, row, clicked) && col >= 0 && (clicked == t.id || io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) first_col_ = col;
      const bool chosen = FirstTakes(t) && row == t.id && (col < 0 || first_col_ == col);
      float& lit = first_lit_[size_t(std::clamp(t.id, 0, 11))];
      if (FirstTakes(t) && live) lit = std::clamp(lit + PanelStep(io) * (chosen ? 7.0f : -7.0f), 0.0f, 1.0f);
      const float e = FirstTakes(t) ? PanelSmooth(live ? lit : chosen ? 1.0f : 0.0f) : 0;
      const bool ink = e > 0.5f;
      const ImU32 word = !t.on ? kit::glass::kInk2 : ink ? kit::paper::kInk : kit::glass::kInk, soft = ink ? kit::paper::kInk2 : kit::glass::kInk2;
      switch (t.kind) {
        case FirstItem::kRow: {
          FirstPaper(d, st, r0, r1, e, chosen);
          float end = r1.x - st(12);
          const float cap = st(18) * std::min(k, 1.25f), top = r0.y + st(8) * k, my = top + cap * 0.5f;
          if (t.mark >= 0) {
            const float s = st(t.mark == 2 || t.mark == 3 ? 38 : 22), hh = st(20), mx = end - s, m0 = (r0.y + r1.y - hh) * 0.5f;
            const ImU32 line = ink ? kit::paper::kInk : kit::glass::kInk2;
            if (t.mark == 2 || t.mark == 3) {
              d->AddRectFilled(ImVec2(mx, m0), ImVec2(mx + s, m0 + hh), t.mark == 3 ? kit::kGreen : IM_COL32(120, 116, 100, 150), hh * 0.5f);
              d->AddCircleFilled(ImVec2(t.mark == 3 ? mx + s - hh * 0.5f : mx + hh * 0.5f, m0 + hh * 0.5f), hh * 0.36f, IM_COL32(255, 255, 255, 255), 20);
            } else if (t.mark < 2) {
              d->AddRect(ImVec2(mx, m0), ImVec2(mx + hh, m0 + hh), line, st(2), 0, st(2));
              if (t.mark == 1) {
                d->AddLine(ImVec2(mx + st(4), m0 + st(10)), ImVec2(mx + st(9), m0 + st(15)), ink ? kit::kGreen : kit::kGreenBright, st(3));
                d->AddLine(ImVec2(mx + st(9), m0 + st(15)), ImVec2(mx + st(17), m0 + st(4)), ink ? kit::kGreen : kit::kGreenBright, st(3));
              }
            } else {
              d->AddCircle(ImVec2(mx + hh * 0.5f, m0 + hh * 0.5f), hh * 0.45f, line, 24, st(2));
              if (t.mark == 5) d->AddCircleFilled(ImVec2(mx + hh * 0.5f, m0 + hh * 0.5f), hh * 0.24f, ink ? kit::kGreen : kit::kGreenBright, 20);
            }
            end = mx - st(10);
          } else if (!t.side.empty()) {
            const float s = NpFit(f.ui_bold, st(14), t.side, w * 0.5f), sw = kit::TextWidth(f.ui_bold, s, t.side);
            kit::PixelText(d, f.ui_bold, s, ImVec2(end - sw, my - s * 0.66f), ink ? kit::paper::kInk : kit::kGold, t.side.c_str()), end -= sw + st(10);
          } else if (ink) {
            const float gw = kit::Glyph(nullptr, PromptStyle(), t.glyph, KeyFor(t.glyph), ImVec2(0, 0), st(20), false);
            kit::Glyph(d, PromptStyle(), t.glyph, KeyFor(t.glyph), ImVec2(end - gw, (r0.y + r1.y) * 0.5f), st(20)), end -= gw + st(9);
          }
          const std::string name = Upper(t.name);
          const float tx = r0.x + st(14) + st(4) * e, sized = PanelCap(kit::GameFont::kHeadlineMedium, cap, name, end - tx);
          kit::GameText(d, kit::GameFont::kHeadlineMedium, sized, ImVec2(tx, my - sized * 0.5f), word, name);
          if (!t.line.empty()) kit::Wrapped(d, kit::BodyFont(), line, ImVec2(tx, top + cap + st(5) * k), soft, t.line, w - st(t.mark >= 0 ? 74 : 34));
          if (!ink) PanelRule(d, st, r0.x + st(12), r1.x - st(12), r1.y + st(1));
          break;
        }
        case FirstItem::kVideo: {  // a picture with the player's mark; nothing is asked of YouTube before it is pressed
          FirstPaper(d, st, r0, r1, e, chosen);
          const float hh = r1.y - r0.y - st(16);
          const ImVec2 p0(r0.x + st(10), r0.y + st(8)), p1(p0.x + hh * 16 / 9, p0.y + hh);
          d->AddRectFilled(p0, p1, IM_COL32(20, 22, 16, 255));
          std::error_code ec;
          const fs::path thumb = TutorialDir() / "thumb.jpg";
          kit::DrawImageFile(d, fs::exists(thumb, ec) ? thumb : ExecutableDir() / "data" / "loading" / (std::string(kSlides[0].file) + ".jpg"), p0, p1, false, false, 640);
          d->AddRectFilled(p0, p1, IM_COL32(0, 0, 0, chosen ? 30 : 70));
          NewsPlayMark(d, ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f), st(chosen ? 34 : 30));
          const float tx = p1.x + st(14), room = r1.x - st(12) - tx, cap = PanelCap(kit::GameFont::kHeadlineMedium, st(19) * std::min(k, 1.25f), Upper(t.name), room);
          const float high = cap + st(8) + kit::WrappedHeight(kit::BodyFont(), line, t.line, room), y0 = (r0.y + r1.y - high) * 0.5f;
          kit::GameText(d, kit::GameFont::kHeadlineMedium, cap, ImVec2(tx, y0), word, Upper(t.name));
          kit::Wrapped(d, kit::BodyFont(), line, ImVec2(tx, y0 + cap + st(8)), soft, t.line, room);
          break;
        }
        case FirstItem::kBox: {
          kit::Spaced(d, f.typed, st(12), ImVec2(r0.x + st(10), y + st(2)), chosen ? kit::kCream : kit::kGold, Upper(t.name), st(1.2f));
          if (!t.side.empty()) {  // a button that acts on it
            const float gw = kit::Glyph(nullptr, PromptStyle(), t.glyph, "F5", ImVec2(0, 0), st(16), false), sw = kit::TextWidth(f.ui, st(12), t.side);
            const ImVec2 s0(r1.x - st(12) - sw - st(6) - gw, y - st(1)), s1(r1.x - st(4), y + st(18));
            kit::Glyph(d, PromptStyle(), t.glyph, "F5", ImVec2(s0.x, y + st(9)), st(16));
            kit::PixelText(d, f.ui, st(12), ImVec2(s0.x + gw + st(6), y + st(1)), kit::glass::kInk2, t.side.c_str());
            if (live && ImGui::IsMouseHoveringRect(s0, s1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) in.y = true, clicked = -1;
          }
          const ImVec2 b0(r0.x + st(8), y + st(20)), b1(r1.x - st(8), y + st(20) + st(42) * k - st(2));
          const bool types = live && t.on && (chosen || sheet == First::kOld || (t.id == 0 && row > 1));
          NpBox(d, st, b0, b1, t.mark >= 0 ? std::string() : name_box_text_(t.id), types, chosen, name_box_count_(t.id), false, st(21));
          if (!t.line.empty()) kit::Wrapped(d, kit::BodyFont(), line, ImVec2(r0.x + st(10), b1.y + st(5)), t.bad ? kit::glass::kRed : kit::glass::kInk2, t.line, w - st(20));
          break;
        }
        case FirstItem::kCells: {  // a recovery code, five letters to a box
          const float gap = st(5), cw = (w - st(16) - 3 * gap) / 4;
          const size_t at = std::min<size_t>(3, name_text_.size() / 5);
          for (size_t i = 0; i < 4; ++i) {
            const ImVec2 c0(r0.x + st(8) + float(i) * (cw + gap), y + st(4)), c1(c0.x + cw, y + st(4) + st(42) * k);
            NpBox(d, st, c0, c1, i * 5 < name_text_.size() ? name_text_.substr(i * 5, 5) : std::string(), live && i == at, chosen && i == at, "", true, st(17), i == at);
          }
          if (!t.line.empty()) kit::Wrapped(d, kit::BodyFont(), line, ImVec2(r0.x + st(10), y + st(56) * k), t.bad ? kit::glass::kRed : kit::glass::kInk2, t.line, w - st(20));
          break;
        }
        case FirstItem::kHead:
          if (t.id == -2) {
            d->AddText(f.typed, NpFit(f.typed, st(14), t.line, w - st(20), 0), ImVec2(r0.x + st(10), y + st(8) * k), kit::kGold, t.line.c_str());
            break;
          }
          kit::Spaced(d, f.typed, NpFit(f.typed, st(12.5f), Upper(t.line), w - st(20), st(1.4f)), ImVec2(r0.x + st(10), y + st(9) * k), kit::kGold, Upper(t.line), st(1.4f)); break;
        case FirstItem::kText: kit::Wrapped(d, kit::BodyFont(), FirstTextSize(st, k), ImVec2(r0.x + st(10), y), t.bad ? kit::glass::kRed : kit::glass::kInk, t.line, w - st(20)); break;
        case FirstItem::kWarn: {
          d->AddRectFilled(ImVec2(r0.x + st(8), y + st(2)), ImVec2(r1.x - st(8), y + h - st(6) * k), IM_COL32(6, 7, 4, 120), st(3));
          d->AddRectFilled(ImVec2(r0.x + st(8), y + st(2)), ImVec2(r0.x + st(12), y + h - st(6) * k), t.mark == 1 ? kit::kGreenBright : kit::kStamp, st(2), ImDrawFlags_RoundCornersLeft);
          if (t.mark == 1) kit::GameText(d, kit::GameFont::kHeadlineMedium, PanelCap(kit::GameFont::kHeadlineMedium, st(15), Upper(t.name), w - st(40)), ImVec2(r0.x + st(20), y + st(5) * k), kit::kGreenBright, Upper(t.name));
          else kit::Spaced(d, f.typed, NpFit(f.typed, st(12), Upper(t.name), w - st(40), st(1.2f)), ImVec2(r0.x + st(20), y + st(6) * k), kit::glass::kRed, Upper(t.name), st(1.2f));
          kit::Wrapped(d, kit::BodyFont(), line, ImVec2(r0.x + st(20), y + st(21) * k + st(1)), kit::glass::kInk, t.line, w - st(36));
          break;
        }
        case FirstItem::kCard: OldCard(d, st, ImVec2(r0.x + st(8), y + st(2)), ImVec2(r1.x - st(8), y + h - st(8))); break;
        case FirstItem::kPaper: {
          kit::Card(d, ImVec2(r0.x + st(8), y + st(2)), ImVec2(r1.x - st(8), y + h - st(8) * k), st.u);
          const float s = NpFit(f.typed, st(20), t.line, w - st(36)), tw = kit::TextWidth(f.typed, s, t.line);
          kit::PixelText(d, f.typed, s, ImVec2((r0.x + r1.x - tw) * 0.5f, y + (h - st(6) * k) * 0.5f - s * 0.6f), kit::paper::kInk, t.line.c_str());
          break;
        }
      }
      FadeFrom(d, first, c);
      y += h;
    }
    if (!live) return -1;
    if (clicked >= 0) pressed = row = clicked;
    if (in.accept && steered && !may.empty()) pressed = row;
    return pressed;
  }
  std::string name_box_text_(int id) const { return first_at_ == First::kOld ? old_name_ : id == 1 ? tag_text_ : name_text_; }
  std::string name_box_count_(int id) const {
    if (first_at_ == First::kOld) return fmt::format("{}/16", old_name_.size());
    return id == 1 ? fmt::format("{}/{}", tag_text_.size(), text_filter::kTagMax) : fmt::format("{}/{}", player_name::Chars(name_text_), kNameMax);
  }

  // ---- the sheets ----
  // Six cards, each with its flag and its own name. The words follow the one that is chosen, so that everybody sees what they get.
  void FirstLanguages(ImDrawList* d, const ImGuiIO& io, const Stage& st, ImVec2 a, ImVec2 b, bool live, Input& in) {
    const kit::Fonts& f = kit::GetFonts();
    int& row = first_row_[int(First::kLanguage)];
    constexpr int kAcross = 3;
    const int was = row;
    if (live) {
      if (in.left) row = (row + lang::kCount - 1) % lang::kCount;
      if (in.right) row = (row + 1) % lang::kCount;
      if (in.up || in.down) row = (row + kAcross) % lang::kCount;
    }
    int clicked = -1;
    const float gap = st(12), x0 = a.x + st(16), w = b.x - a.x - st(32), cw = (w - gap * (kAcross - 1)) / kAcross, ch = st(122);
    const std::string say = TR("The game and these menus will be in English from now on. You can change it any time in Settings.");
    const float y0 = a.y + st(8) + kit::WrappedHeight(kit::BodyFont(), st(16), say, w) + st(14);
    kit::Wrapped(d, kit::BodyFont(), st(16), ImVec2(x0, a.y + st(4)), kit::glass::kInk, say, w);
    const lang::Lang system = lang::SystemLanguage();
    for (int i = 0; i < lang::kCount; ++i) {
      const lang::Lang l = lang::Lang(i);
      const ImVec2 r0(x0 + float(i % kAcross) * (cw + gap), y0 + float(i / kAcross) * (ch + gap)), r1(r0.x + cw, r0.y + ch);
      if (live) PanelMouse(io, r0, r1, true, i, row, clicked);
      float& lit = first_lit_[size_t(i)];
      if (live) lit = std::clamp(lit + PanelStep(io) * (row == i ? 7.0f : -7.0f), 0.0f, 1.0f);
      const float e = PanelSmooth(live ? lit : row == i ? 1.0f : 0.0f);
      d->AddRectFilled(r0, r1, IM_COL32(241, 234, 211, 14), st(4));
      d->AddRect(r0, r1, IM_COL32(241, 234, 211, 46), st(4), 0, 1.0f);
      FirstPaper(d, st, r0, r1, e, row == i);
      const bool ink = e > 0.5f;
      const ImVec2 f0(r0.x + st(16), r0.y + st(16)), f1(f0.x + st(66), f0.y + st(44));
      d->AddRectFilled(ImVec2(f0.x - st(1.5f), f0.y - st(1.5f)), ImVec2(f1.x + st(1.5f), f1.y + st(1.5f)), IM_COL32(255, 255, 255, 255));
      DrawLanguageFlag(d, l, f0, f1);
      const float s = NpFit(f.ui_bold, st(22), lang::OwnName(l), cw - st(32));
      kit::PixelText(d, f.ui_bold, s, ImVec2(r0.x + st(16), r1.y - st(42)), ink ? kit::paper::kInk : kit::glass::kInk, lang::OwnName(l));
      if (l == system) {
        const std::string mark = TR("YOUR SYSTEM");
        const float room = r1.x - st(12) - f1.x - st(10), ms = NpFit(f.typed, st(12), mark, room);
        kit::PixelText(d, f.typed, ms, ImVec2(r1.x - st(12) - kit::TextWidth(f.typed, ms, mark), f0.y), ink ? kit::paper::kInk2 : kit::kGold, mark.c_str());
      }
    }
    if (!live) return;
    if (clicked >= 0) row = clicked;
    if (row != was) lang::SetCurrent(lang::Lang(row));
    if (clicked >= 0 || in.accept || in.start) {
      ChooseLanguage(lang::Lang(row), "the first start");
      if (first_due_) FirstStart();
      return FirstGo(first_installs_ && !first_files_ ? First::kWelcome : FirstNext());
    }
    if (in.back && quit_) quit_();
  }
  // The game made from the player's files: three steps and one bar. It goes on by itself.
  void FirstBuilding(ImDrawList* d, const ImGuiIO& io, const Stage& st, ImVec2 a, ImVec2 b, bool live, Input& in) {
    const kit::Fonts& f = kit::GetFonts();
    const double now = ImGui::GetTime();
    const bool copied = first_files_ && !setup_progress_, read = copied && first_game_ && FirstRead(), art = read && FirstArt();
    const float x = a.x + st(20), w = b.x - a.x - st(40);
    float y = a.y + st(6);
    const std::string say = TR("Reborn is now built from your own game files. This happens only once.");
    kit::Wrapped(d, kit::BodyFont(), st(16), ImVec2(x, y), kit::glass::kInk, say, w);
    y += kit::WrappedHeight(kit::BodyFont(), st(16), say, w) + st(30);
    double part = 0;
    std::string count;
    if (setup_progress_) {
      const double done = double(setup_progress_->done), total = std::max(1.0, double(setup_progress_->total));
      part = done / total, count = TRF("{} of {} MB", uint64_t(done) >> 20, uint64_t(total) >> 20);
    }
    const double since = first_game_ ? now - first_game_at_ : 0;
    const float want = !copied ? 0.72f * float(part) : !read ? 0.72f + 0.14f * float(1 - std::exp(-since / 4)) : !art ? 0.86f + 0.12f * float(1 - std::exp(-since / 6)) : 1.0f;
    first_build_ += (std::max(want, first_build_) - first_build_) * std::min(1.0f, io.DeltaTime * 6);
    const std::string names[] = {TR("Copying your files"), TR("Starting the game"), TR("Getting its fonts and pictures")};
    const int at = art ? 3 : read ? 2 : copied ? 1 : 0;
    for (int i = 0; i < 3; ++i) {
      const int how = i < at ? 2 : i == at ? 1 : 0;
      StepMark(d, st, ImVec2(x + st(10), y), how, false);
      const float cw = i == at && !count.empty() ? kit::TextWidth(f.typed, st(14), count) : 0;
      const float s = NpFit(f.ui_bold, st(18), names[i], w - st(34) - (cw > 0 ? cw + st(12) : 0));
      kit::PixelText(d, f.ui_bold, s, ImVec2(x + st(32), y - s * 0.64f), how ? kit::glass::kInk : kit::glass::kInk2, names[i].c_str());
      if (cw > 0) kit::PixelText(d, f.typed, st(14), ImVec2(x + w - cw, y - st(9)), kit::kGold, count.c_str());
      y += st(38);
    }
    y += st(2);
    d->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + st(6)), IM_COL32(241, 234, 211, 46), st(3));
    if (first_build_ > 0.004f) d->AddRectFilled(ImVec2(x, y), ImVec2(x + w * first_build_, y + st(6)), kit::kGold, st(3));
    if (!copied && now - first_piece_at_ > 90) kit::Wrapped(d, kit::BodyFont(), st(13), ImVec2(x, y + st(14)), kit::glass::kInk2, TR("This is taking longer on your PC, but it is still working."), w);
    if (live && in.back) first_quit_ = true, popup_row_ = 0;
  }
  void FirstChoose(int id) {
    if (first_files_) return;
#if defined(_WIN32)
    if (device_ == Device::kPad) return void((first_browse_ = true, BrowseOpen()));
    const fs::path picked = Pick(id == 2 ? BrowseForPackage : BrowseForFolder);
    settle_until_ = ImGui::GetTime() + 0.35;  // the press that closed the window does not act again
    FirstTake(picked);
#else
    (void)id;
    first_browse_ = true, BrowseOpen();
#endif
  }
  std::string FirstAfterName() { return old_turn_ ? TR("Next, your old stats join it") : OldOffered() ? TR("Next: did you play the original?") : TR("Next is voice chat, the last step"); }
#include <bf/reborn/menu/old_stats_box.inc>
  void FirstSheet(ImDrawList* d, const ImGuiIO& io, const Stage& st, First sheet, ImVec2 a, ImVec2 b, bool live, Input& in) {
    const ImVec2 i0(a.x + st(8), a.y + st(74)), i1(b.x - st(8), b.y - st(kFirstFoot + 6));
    using I = FirstItem;
    std::vector<FirstItem> v;
    const auto go = [&] { return FirstItems(d, io, st, sheet, v, i0, i1, live, in); };
    switch (sheet) {
      case First::kLanguage: return FirstLanguages(d, io, st, i0, i1, live, in);
      case First::kBuild: return FirstBuilding(d, io, st, i0, i1, live, in);
      case First::kWelcome: {
        if (live && (in.left || in.right)) first_col_ = in.right ? 1 : 0;
        const float mid = i0.x + (i1.x - i0.x) * 0.48f;
        v.push_back({I::kText, -1, "", TR("Reborn needs the game files from your own Xbox 360 copy. You only choose them once. No game files are downloaded or shared.")});
        if (!setup_error_.empty()) v.push_back({I::kWarn, -1, TR("THAT DID NOT WORK"), TR(setup_error_)});
        if (!first_beside_.empty()) v.push_back({I::kRow, 1, TR("USE THE FILES I HAVE HERE"), TRF("We found your game files beside the program: {}", first_beside_.filename().string().substr(0, 12) + "...")});
        v.push_back({I::kRow, 2, TR("CHOOSE THE GAME PACKAGE"), TR("One single file, from your console's drive or a backup you made")});
        v.push_back({I::kRow, 3, TR("CHOOSE AN UNPACKED FOLDER"), TR("A folder that holds default.xex")});
        const int left = FirstItems(d, io, st, sheet, v, i0, ImVec2(mid - st(8), i1.y), live, in, 0);
        v.clear();
        v.push_back({I::kHead, -1, "", TR("HOW TO GET THEM")});
        v.push_back({I::kVideo, 6, TR("WATCH THE VIDEO"), TR("3 minutes, a fan made guide by Leotseil Gaming")});
        v.push_back({I::kText, -1, "", TR("1. Format a USB drive on your Xbox 360, and copy the game to it in the console's storage settings.")});
        v.push_back({I::kText, -1, "", TR("2. Open the drive on your PC with a tool such as Velocity or Horizon. A backup that you made before is fine too.")});
        v.push_back({I::kText, -1, "", TR("3. The game is the single file in the folder 5841097E\\000D0000. Choose it here, or drop it on this window.")});
        v.push_back({I::kRow, 7, TR("OPEN THE GUIDE"), TR("On our website, in your browser")});
        d->AddLine(ImVec2(mid, i0.y + st(4)), ImVec2(mid, i1.y - st(4)), IM_COL32(241, 234, 211, 40), 1.0f);
        const int right = FirstItems(d, io, st, sheet, v, ImVec2(mid + st(8), i0.y), i1, live, in, 1);
        if (!live) return;
        if (left == 1) return FirstTake(first_beside_);
        if (left == 2 || left == 3) return FirstChoose(left);
        if (right == 6) return OpenTutorial("the first start");
        if (right == 7) return OpenUrl(kGameFilesGuideUrl);
        if (in.back) FirstGo(First::kLanguage, true);
        return;
      }
      case First::kSoldier: {
        const int row = first_row_[int(sheet)];
        if (live && !code_mode_) TagSwitch(row == 1);
        bool ok = true;
        const std::string said = NpNameLine(ok);
        const bool busy = acct_busy_.load(), online = AccountOnline(), have = NameProtected() && NpSameAsSaved();
        const bool tag_bad = !tag_refusal_.empty();
        v.push_back({I::kBox, 0, TR("SOLDIER NAME"), ok || tag_bad ? std::string() : said, TR("Random name"), -1, true, true, kit::Button::kY});
        v.push_back({I::kBox, 1, TR("CLAN TAG"), tag_bad ? tag_refusal_ : TR("You can leave this empty."), "", -1, true, tag_bad});
        const bool protects = np_protect_ && online;
        v.push_back({I::kRow, 2, TR("PROTECT THIS NAME"), !online ? TR("Not available, because you are not using the Reborn servers.")
                                 : have || protects               ? TR("Only you can use it. Free, no email, no password.")
                                                                  : TR("Other players can use this name too."),
                     "", have || protects ? 3 : 2, online && !have});
        v.push_back({I::kRow, 3, TR("I HAVE A RECOVERY CODE"), TR("Bring back a name you protected"), "", -1, online && !have});
        v.push_back({I::kRow, 4, busy ? TR("PROTECTING...") : TR("SAVE MY NAME"),
                     protects && !have ? TR("Next, you get a code that proves the name is yours") : FirstAfterName()});  // (stays the chosen row while it works)
        if (!acct_message_.empty() && !busy) v.push_back({I::kText, -1, "", acct_message_, "", -1, false, acct_message_bad_});
        Input none;
        const int act = FirstItems(d, io, st, sheet, v, i0, i1, live, name_keys_ ? none : in);
        if (!live) return;
        FirstKeys(d, io, st, in, act, a, b);
        if (name_keys_ || busy) return;
        if (in.y || ImGui::IsKeyPressed(ImGuiKey_F5, false)) TagSwitch(false), NameRandom(), acct_message_.clear();
        if (act == 2) np_protect_ = !np_protect_;
        else if (act == 3) FirstGo(First::kRecover);
        else if (act == 4 || (act >= 0 && act < 2 && accept_from_key_ && in.accept)) TagSwitch(false), acct_message_.clear(), NpSave();
        else if (in.back) first_quit_ = true, popup_row_ = 0;  // (the game runs already: nothing before this can be asked again)
        return;
      }
      case First::kCode: {
        std::string code = account::FormatCode(settings_.Get("account_code", ""));
        for (char& c : code) c = c == '-' ? ' ' : c;
#if defined(BF_DEV_TOOLS)
        if (code.empty()) code = "EXAMP LECOD ENOTR EALOO";
#endif
        const bool noted = !np_note_.empty() && ImGui::GetTime() - np_note_at_ < 3;
        // The name keeps its own letters: a heading's go small, and "PacificEagle71" is not "Pacificeagle71".
        std::string named = TR("{} IS PROTECTED");
        if (const size_t at = named.find("{}"); at != std::string::npos) named.replace(at, 2, "0");  // a sentence begins with it
        named = kit::Sentence(named);
        if (const size_t at = named.find('0'); at != std::string::npos) named.replace(at, 1, settings_.Get("account_name", ""));
        v.push_back({I::kHead, -2, "", named});
        v.push_back({I::kText, -1, "", TR("You only see this code once. Save it and keep it private. Nobody can reset it or send it to you again, and anyone who has it can take your name.")});
        v.push_back({I::kPaper, -1, "", code});
        v.push_back({I::kRow, 0, TR("COPY CODE"), noted && np_note_ == TR("COPIED") ? TR("COPIED") : TR("Put it in a password manager, or photograph it")});
        v.push_back({I::kRow, 1, TR("OPEN THE FOLDER"), TR("A copy is saved on this PC. Deleting the game folder deletes it too")});
        v.push_back({I::kRow, 2, TR("I HAVE SAVED MY CODE"), TR("Tick this to continue"), "", np_ticked_ ? 1 : 0});
        v.push_back({I::kRow, 3, TR("CONTINUE"), FirstAfterName(), "", -1, np_ticked_});
        const int act = go();
        if (!live) return;
        if (act == 0 || in.y) NpCardAct(1);
        else if (act == 1 || in.x) NpCardAct(2);
        else if (act == 2) {
          NpCardAct(3);
          if (np_ticked_) first_row_[int(sheet)] = 3;
        } else if (act == 3) {
          np_pending_save_ = false, NpCardAct(4), FirstNamed();
        }
        return;
      }
      case First::kRecover: {
        const bool busy = acct_busy_.load(), full = name_text_.size() == size_t(account::kCodeLength);
        const std::string wrong = !name_error_.empty() ? name_error_ : acct_message_bad_ ? acct_message_ : std::string();
        v.push_back({I::kText, -1, "", TR("Enter the code you got when you protected your name. Your name, rank and awards then come back on this PC.")});
        v.push_back({I::kCells, 0, "", !wrong.empty() ? wrong : TR("Twenty letters and numbers, in four groups of five."), "", -1, true, !wrong.empty()});
        v.push_back({I::kRow, 1, TR("PASTE"), TR("From the clipboard"), "", -1, !busy});
        v.push_back({I::kRow, 2, busy ? TR("LOOKING IT UP...") : TR("BRING IT BACK"), TR("Your name, your rank and your awards"), "", -1, full && !busy});
        Input none;
        const int act = FirstItems(d, io, st, sheet, v, i0, i1, live, name_keys_ ? none : in);
        if (!live) return;
        FirstKeys(d, io, st, in, act, a, b);
        if (name_keys_ || busy) return;
        if (act == 1) NamePaste(paste::Text(), "the sheet");
        else if (act == 2 || (act == 0 && accept_from_key_ && in.accept)) RecoverAccount();
        else if (in.back) FirstGo(First::kSoldier, true);
        if (name_text_.size() == size_t(account::kCodeLength) && first_row_[int(sheet)] == 1) first_row_[int(sheet)] = 2;
        return;
      }
      case First::kOld: return OldBox(d, ImGui::GetIO(), st, i0, i1, live, in);
      case First::kVoice: {
        const int range = int(std::lround(std::atof(Cvar("bf_voice_range").c_str())));
        const std::string key = Cvar("keybind_push_to_talk");
        if (voice_choice_ < 0) voice_choice_ = settings_.Get("cvar.bf_voice_mode", "") == "push" ? 1 : 0;
        if (live) CaptureKeyInto(in);
        v.push_back({I::kText, -1, "", TR("Voice chat is on in every match. Choose how your microphone works.")});
        v.push_back({I::kRow, 0, TR("OPEN MIC, RECOMMENDED"), TR("Your mic turns on when you speak. There is no button to hold."), "", voice_choice_ == 0 ? 5 : 4});
        v.push_back({I::kRow, 1, TR("PUSH TO TALK"), !capture_.empty() ? TR("PRESS A KEY (ESC KEEPS THE OLD ONE)") : TRF("Your mic only works while you hold {} on the keyboard.", key.empty() ? std::string("B") : key),
                     "", voice_choice_ == 1 ? 5 : 4});
        v.push_back({I::kWarn, -1, TR("BOTH TEAMS HEAR YOU"), TRF("Friends and enemies within about {} metres can hear you. You can change this or turn it off in Settings, Audio.", range > 0 ? range : 50)});
        v.push_back({I::kRow, 2, TR("GOT IT"), TR("The rest is automatic")});
        const int act = go();
        if (!live || !capture_.empty()) return;
        if (act == 0 || act == 1) voice_choice_ = act, first_row_[int(sheet)] = 2;
        if (in.x && first_row_[int(sheet)] != 0) voice_choice_ = 1, capture_ = "keybind_push_to_talk";
        if (act == 2) {
          SetCvar("bf_voice_mode", voice_choice_ == 1 ? "push" : "open");
          REXLOG_INFO("BF setup: voice chat {} (push to talk key {})", voice_choice_ == 1 ? "push to talk" : "open mic", key);
          return FirstGo(First::kPictures);
        }
        if (in.back) FirstGo(OldOffered() ? First::kOld : First::kSoldier, true);
        return;
      }
      case First::kWait: {
        CheckSteamOnce();
        v.push_back({I::kText, -1, "", TR("You do not have to change anything. We pick the best settings for your PC.")});
        v.push_back({I::kRow, 0, TR("CONTROLS"), TR("Sensitivity, buttons, keys")});
        v.push_back({I::kRow, 1, TR("PICTURE"), TR("Preset, frame rate, window")});
        v.push_back({I::kRow, 2, TR("SOUND"), TR("Volumes, headphones, microphone")});
        v.push_back({I::kRow, 4, TR("ADD TO STEAM"), steam_added_ ? TR("In your library") : TR("With its artwork"), "", -1, !steam_added_});
        if (first_ready_) v.push_back({I::kRow, 5, TR("GO ASHORE"), TR("We test the best settings for your PC, then the menu opens")});
        else v.push_back({I::kRow, 5, TR("JUST SHOW ME THE PICTURES"), TR("The menu opens when it is ready")});
        const int act = go();
        if (!live) return;
        // Everything is ready and nobody does anything here: on, as if it had been pressed.
        const bool does = in.up || in.down || in.left || in.right || act >= 0 || std::abs(io.MouseDelta.x) + std::abs(io.MouseDelta.y) > 0;
        if (does || !first_ready_) first_idle_at_ = ImGui::GetTime();
        if (ImGui::GetTime() - first_idle_at_ > 8) return FirstGo(First::kPictures);
        if (act >= 0 && act <= 2) {
          page_ = Page::kSettings, from_home_ = first_away_ = true, from_pause_ = false, tab_ = act == 0 ? kTabControls : act == 1 ? kTabGraphics : kTabAudio;
          first_picture_ = FitPicture(), first_rate_ = settings_.Get("frame_rate", "");
          row_ = 0, scroll_ = 0, sub_ = kSubNone;
        } else if (act == 4) {
          AddToSteam();
        } else if (act == 5 || in.back || in.start) {
          FirstGo(First::kPictures);
        }
        return;
      }
      default: return;
    }
  }
  // A page that was opened from here is left.
  bool FirstBack() {
    if (!first_on_) return false;
    page_ = Page::kSetup, first_away_ = from_home_ = false, first_idle_at_ = ImGui::GetTime();
    settle_until_ = ImGui::GetTime() + 0.25;
    return true;
  }

  // Letters for the box: from the keyboard, or from our keys on the screen for a controller.
  void FirstKeys(ImDrawList* d, const ImGuiIO& io, const Stage& st, Input& in, int act, ImVec2 a, ImVec2 b) {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    g.PlatformImeData.WantTextInput = true;
    g.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID;
    if (acct_busy_.load()) return;
    const size_t before = name_text_.size() + tag_text_.size();
    for (const ImWchar ch : io.InputQueueCharacters) {
      if (code_mode_ || tag_mode_ ? ch < 128 : ch < 128 && NameChar(char(ch)) && player_name::CanType(name_text_)) {
        if (code_mode_) CodeType(char(ch));
        else if (tag_mode_) TagType(char(ch), true);
        else name_text_ += char(ch), name_error_.clear(), name_caps_ = false;
        name_keys_ = false;
      } else if (ch == player_name::kTmCodePoint) {
        NameTypeTm();
      }
    }
    if (paste::Pressed()) NamePaste(paste::Text(), "keys");
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace)) NameDelete();
    if (name_text_.size() + tag_text_.size() != before) acct_message_.clear();
    const int row = first_row_[int(first_at_)];
    const bool box = first_at_ == First::kRecover ? row == 0 : row < 2;
    if (!name_keys_) {
      if (act >= 0 && box && in.accept && !accept_from_key_) name_keys_ = true, name_key_ = 10, in = {};
      return;
    }
    d->PushClipRectFullScreen();  // over the lower rows of the box, which wait meanwhile
    const ImVec2 k0(a.x, b.y - st(300));
    d->AddRectFilled(k0, b, IM_COL32(24, 26, 18, 255), st(6.67f));
    ScenePanel(d, k0, b, st.u, 255);
    const int key = OnScreenKeys(d, st, ImVec2((a.x + b.x) * 0.5f - st(206), k0.y + st(16)), in, name_key_, true, name_caps_, false, nullptr, first_at_ == First::kSoldier && !tag_mode_);
    d->PopClipRect();
    if (key >= 0) {
      const OnKey& k = OnKeys(false, first_at_ == First::kSoldier && !tag_mode_)[size_t(key)];
      if (k.kind == 0) NameType(k.ch);
      else if (k.kind == 1) NameDelete();
      else if (k.kind == 2) name_caps_ = !name_caps_;
      else if (k.kind == 4) NameTypeTm();
      else name_keys_ = false;
    }
    if (in.back) {
      if ((tag_mode_ ? tag_text_ : name_text_).empty()) name_keys_ = false;
      else NameDelete();
    }
    if (in.start) name_keys_ = false;
    if (!name_keys_) {  // on to what comes after the box
      int& at = first_row_[int(first_at_)];
      at = first_at_ == First::kSoldier ? 4 : name_text_.size() == size_t(account::kCodeLength) ? 2 : 1;
      settle_until_ = ImGui::GetTime() + 0.2;
    }
    in = {};
  }

  // ---- the page ----
  static const char* FirstTitle(First f) {
    static constexpr const char* kTitles[] = {N_("CHOOSE YOUR LANGUAGE"), N_("YOUR GAME FILES"), N_("BUILDING YOUR GAME"), N_("YOUR SOLDIER"), N_("YOUR CODE"), N_("YOUR OLD NAME"), N_("VOICE CHAT"), N_("WHILE YOU WAIT"), "", N_("YOUR OLD STATS")};
    return kTitles[int(f)];
  }
  static bool FirstHasBack(First f) { return f == First::kWelcome || f == First::kRecover || f == First::kVoice || f == First::kWait || f == First::kOld; }
  // Each box in the middle, as large as what it holds.
  static void FirstBox(const Stage& st, First f, ImVec2& a, ImVec2& b) {
    static constexpr float kSizes[][2] = {{820, 448}, {1080, 500}, {660, 340}, {560, 560}, {620, 560}, {580, 440}, {680, 540}, {580, 540}, {560, 520}, {640, 570}};
    const float w = kSizes[int(f)][0], h = kSizes[int(f)][1];
    a = st.P(640 - w * 0.5f, 372 - h * 0.5f), b = st.P(640 + w * 0.5f, 372 + h * 0.5f);
  }
  void FirstPanel(ImDrawList* d, const ImGuiIO& io, const Stage& st, First sheet, float off, bool live, Input& in, const FirstState& state) {
    ImVec2 a, b;
    FirstBox(st, sheet, a, b);
    a.x += off, b.x += off;
    const float round = st(6.67f);
    d->AddRectFilled(a, b, IM_COL32(24, 26, 18, 255), round);
    ScenePanel(d, a, b, st.u, 255);
    d->PushClipRect(a, b, true);
    {
      const ImVec2 h0(a.x + st(6), a.y + st(7)), h1(b.x - st(6), a.y + st(65));
      kit::Card(d, h0, h1, st.u);
      d->AddRectFilled(ImVec2(h0.x, h1.y - st(3)), h1, kit::kStamp);
      const std::string word = sheet == First::kWait ? TR("Pictures") : TR("Back"), name = Upper(TR(FirstTitle(sheet)));
      const float my = (h0.y + h1.y) * 0.5f - st(1.5f);
      float x = h1.x;
      if (FirstHasBack(sheet)) {
        const float bw = kit::TextWidth(kit::GetFonts().ui_bold, st(12.5f), word), gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kB, KeyFor(kit::Button::kB), ImVec2(0, 0), st(20), false);
        x = h1.x - st(14) - bw - st(8) - gw;
        const ImVec2 k0(x - st(8), h0.y + st(9)), k1(h1.x - st(6), h1.y - st(12));
        if (live && ImGui::IsMouseHoveringRect(k0, k1)) {
          d->AddRectFilled(k0, k1, IM_COL32(30, 27, 22, 26), st(3));
          if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) in.back = true;
        }
        kit::Glyph(d, PromptStyle(), kit::Button::kB, KeyFor(kit::Button::kB), ImVec2(x, my), st(20));
        kit::PixelText(d, kit::GetFonts().ui_bold, st(12.5f), ImVec2(h1.x - st(14) - bw, my - st(8)), kit::paper::kInk2, word.c_str());
      }
      const float cap = PanelCap(kit::GameFont::kHeadline, st(26), name, x - st(14) - h0.x - st(16));
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(h0.x + st(16), my - cap * 0.5f), kit::paper::kInk, name);
    }
    {  // the foot: which step this is; of the choices while one waits, how far the rest is
      const float y = b.y - st(kFirstFoot), my = (y + b.y) * 0.5f;
      d->AddRectFilled(ImVec2(a.x + 1, y), ImVec2(b.x - 1, b.y - 1), IM_COL32(6, 7, 4, 105), st(6), ImDrawFlags_RoundCornersBottom);
      PanelRule(d, st, a.x + 1, b.x - 1, y);
      ImFont* const f = kit::GetFonts().typed;
      if (sheet == First::kWait) {
        kit::Wrapped(d, f, st(12), ImVec2(a.x + st(20), y + st(6)), kit::glass::kInk2, state.words, b.x - a.x - st(40));
        const ImVec2 b0(a.x + st(20), b.y - st(12)), b1(b.x - st(20), b.y - st(8));
        d->AddRectFilled(b0, b1, IM_COL32(241, 234, 211, 46), st(2));
        d->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * load_bar_, b1.y), kit::kGold, st(2));
      } else {
        const int old = OldOffered() || sheet == First::kOld, steps = (first_installs_ ? 5 : 3) + old;
        const int step = sheet == First::kLanguage ? 1 : sheet == First::kWelcome ? 2 : sheet == First::kBuild ? 3 : sheet == First::kVoice ? steps : sheet == First::kOld ? steps - 1 : steps - 1 - old;
        std::string t = TRF("Step {} of {}", step, steps);
        if (sheet == First::kWelcome) t += "  \xC2\xB7  " + std::string(TR("Nothing is copied until the files are checked."));
        const float dash = st(26), gap = st(5), x0 = b.x - st(20) - float(steps) * dash - float(steps - 1) * gap;
        const float s = NpFit(f, st(13), t, x0 - st(16) - a.x - st(20));
        kit::PixelText(d, f, s, ImVec2(a.x + st(20), my - s * 0.62f), kit::glass::kInk2, t.c_str());
        for (int i = 0; i < steps; ++i) {
          const float x = x0 + float(i) * (dash + gap);
          d->AddRectFilled(ImVec2(x, my - st(1.5f)), ImVec2(x + dash, my + st(1.5f)), i < step ? kit::kGold : IM_COL32(241, 234, 211, 60), st(1.5f));
        }
      }
    }
    FirstSheet(d, io, st, sheet, a, b, live, in);
    d->PopClipRect();
  }
  void FirstPage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("first start");
    if (FitOn()) return;  // its pictures go on over everything (preset_test.inc)
    const Stage st = StageOf(io);
    if (!Settled()) in = {};
    // What a drop on the window brought (OnFileDrop).
    if (fs::path dropped = std::exchange(first_dropped_, {}); !dropped.empty() && !first_files_ && first_installs_) FirstTake(dropped);
#if defined(BF_DEV_TOOLS)
    // BF_DEV_SETUP_PICK=<path> (tests): picked for the player a few seconds after the page shows.
    static bool dev_picked = false;
    static const double pick_at = std::getenv("BF_DEV_SETUP_PICK_AT") ? std::atof(std::getenv("BF_DEV_SETUP_PICK_AT")) : 4.0;
    if (const char* v = std::getenv("BF_DEV_SETUP_PICK"); v && *v && !dev_picked && !first_files_ && first_at_ == First::kWelcome && first_cover_ >= 1 && ImGui::GetTime() > pick_at) dev_picked = true, FirstTake(v);
#endif
    const FirstState state = FirstLine();
    first_cover_ = std::clamp(first_cover_ + PanelStep(io) / (first_back_ ? 0.30f : 0.42f), 0.0f, 1.0f);
    const float t = first_cover_;
    const bool pictures = first_at_ == First::kPictures, moves = t < 1;
    if (pictures && !moves) {
      load_want_ = state.bar;
      LoadingPage(d, io, 1, in, "");
      PrepSteps(d, io, state.at, state.part, state.count, state.note);
      if (!first_ready_) {
        std::vector<Cue> cues = {{kit::Button::kB, TR("Choices")}};
        const float w = PromptsWidth(st, cues, 14);
        Prompts(d, st, ImVec2(st.P(1232, 0).x - w, st.P(0, 34).y), cues, in, 14);
        if (in.back) FirstGo(First::kWait, true);
      }
      return;
    }
    load_want_ = first_at_ == First::kWait ? state.bar : 0, load_panel_ = true;
    Input still;
    LoadingPage(d, io, 1, still, "", false);
    load_panel_ = false;
    kit::KeepColours keep(d);
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(9, 10, 7, int(120 * (pictures ? 1 - t : 1))));
    // One box goes to the side and fades, then the next comes in from the other.
    const bool busy = first_browse_ || first_quit_ || steam_ask_ || steam_job_;
    const float way = st(first_back_ ? -70.0f : 70.0f);
    const auto box = [&](First sheet, float off, float alpha, bool live) {
      const int from = d->VtxBuffer.Size;
      FirstPanel(d, io, st, sheet, off, live, live ? in : still, state);
      if (alpha < 1) FadeFrom(d, from, alpha);
    };
    if (!moves) {
      const bool asks = first_quit_;
      box(first_at_, 0, 1, !busy);
      if (first_quit_ && !asks) in = {}, settle_until_ = ImGui::GetTime() + 0.25;  // the press that asks does not answer
    } else if (t < 0.4f) box(first_under_, -way * (t / 0.4f) * (t / 0.4f), 1 - t / 0.4f, false);
    else if (!pictures) box(first_at_, way * (1 - PanelEase((t - 0.4f) / 0.6f)), PanelEase((t - 0.4f) / 0.6f), false);
    if (!moves && !busy) {
      std::vector<Cue> cues;
      const bool files = first_at_ == First::kWelcome;
      if (first_at_ == First::kLanguage || files) cues = {{kit::Button::kA, TR("Choose")}, {kit::Button::kB, files ? TR("Back") : TR("Quit")}};
      else if (first_at_ == First::kBuild) cues = {{kit::Button::kB, TR("Quit")}};
      else if (first_at_ == First::kSoldier && !name_keys_) cues = {{kit::Button::kA, TR("Choose")}, {kit::Button::kB, TR("Quit")}};
      else if (first_at_ == First::kVoice && first_row_[int(First::kVoice)] != 0) cues = {{kit::Button::kA, TR("Choose")}, {kit::Button::kX, TR("Change the key")}};
      ImVec2 a, b;
      FirstBox(st, first_at_, a, b);
      if (!cues.empty()) Prompts(d, st, ImVec2((a.x + b.x - PromptsWidth(st, cues, 14)) * 0.5f, b.y + st(12)), cues, still, 14);
    }
    if (first_browse_) {
      std::vector<Cue> cues = {{kit::Button::kA, TR("Open")}};
      if (!browse_dir_.empty()) cues.push_back({kit::Button::kX, TR("Use this folder")});
      cues.push_back({kit::Button::kRB, TR("Places")});
      cues.push_back({kit::Button::kB, TR("Back")});
      Prompts(d, st, st.P(100, 672), cues, in, 14);
      fs::path picked;
      if (BrowseDraw(d, io, st, in, picked)) first_browse_ = false, FirstTake(picked);
      else if (!browsing_) first_browse_ = false;
    } else if (first_quit_) {
      bool yes = false;
      if (Question(d, io, st, TR("STOP SETTING UP?"), TR("Unfinished steps start again next time. Your choices are saved."), TR("Go on"), TR("Quit"), in, yes)) {
        first_quit_ = false;
        if (yes && quit_) quit_();
      }
    } else {
      SteamDialog(d, io, st, in);
    }
  }
  // A file or a folder that is dropped on the window.
  struct FirstDrop : rex::ui::WindowListener {
    GameMenu* owner = nullptr;
    rex::ui::Window* window = nullptr;
    void leave() {
      if (rex::ui::Window* const from = std::exchange(window, nullptr)) from->RemoveListener(this);
    }
    ~FirstDrop() override { leave(); }
    void OnClosing(rex::ui::UIEvent&) override { leave(); }
    void OnFileDrop(rex::ui::FileDropEvent& event) override {
      if (owner) owner->first_dropped_ = event.filename();
    }
  };
  FirstDrop first_drop_;
  fs::path first_dropped_;
  // Behind a page of the settings that was opened from here: the pictures, darker.
  void FirstBackdrop(ImDrawList* d, ImVec2 sz) {
    load_panel_ = true;
    Input still;
    load_want_ = FirstLine().bar;
    LoadingPage(d, ImGui::GetIO(), 1, still, "", false);
    load_panel_ = false;
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(13, 15, 10, 150));
  }

  // An update, or another card or driver: no sheet, the pictures and one line (ShadersPage).
  void PreparingPage(ImDrawList* d, ImGuiIO& io, uint32_t done, uint32_t queued, bool counted, bool update, bool driver) {
    std::string words = update ? TRF("Getting version {} ready", BfVersion()) : driver ? std::string(TR("New graphics card or driver. Building shaders.")) : std::string(TR("Reading the game's shaders"));
    if (counted && queued) words += (update || driver ? " \xC2\xB7 " : " \xC2\xB7 ") + TRF("{} of {}", done, queued);
    load_want_ = counted && queued ? 0.1f + 0.5f * float(done) / float(queued) : 0.08f;
    Input in;
    LoadingPage(d, io, 1, in, words);
    load_base_ = load_bar_;
  }
