  // The maps that this PC makes from the player's game files (level_making.h, docs/r2d/rush-sea.md): each is made before the join
  // begins, the page says what is done, and one that cannot be made is said in plain words before the game would need it. A part of
  // Reborn's menu class, after join_page.inc.

  // ---- what is made while somebody waits ----
  bf::reborn::level_making::Making makes_;  // no folder: nothing
  double makes_seen_ = 0, makes_looked_ = -1;
  double makes_total_ = 0;                        // seconds of it in this run: the clocks of a page that waits stand still for them
  double makes_at_load_ = 0, makes_at_next_ = 0;  // that number when the load began, of a join and of the server's next map
  // Each frame, before anything asks for the clocks.
  void MakingTick() {
    namespace making = bf::reborn::level_making;
    const double now = MenuTime();
    // The server of a match of one's own makes it, and this game gets it from there (private_match.cpp).
    making::Making other;
    if (pm_hosting_ && MenuDriverStage() < 5) {
      if (now - makes_looked_ > 0.1) makes_looked_ = now, makes_other_ = making::others_make(UserDir() / "cache" / "levels");
      other = makes_other_;
    }
    makes_ = making::now();
    if (!makes_.awaited) makes_ = other;
    if (!makes_.folder.empty()) makes_total_ += std::clamp(now - makes_seen_, 0.0, 5.0);
    makes_seen_ = now;
    if (!makes_.folder.empty() && makes_.folder == join_level_) join_makes_ = true;
    g_level_is_made.store(!makes_.folder.empty(), std::memory_order_relaxed);
  }
  bf::reborn::level_making::Making makes_other_;

  // The line under the step: what is done now, and that it is not so each time. Or that it is, and why.
  std::string MakingNote() const {
    namespace making = bf::reborn::level_making;
    static constexpr const char* kParts[making::kParts] = {N_("Reading the game's files"), N_("Setting up the bases"), N_("Drawing the map"), N_("Packing")};
    const bool made = !makes_.folder.empty();
    const making::Disk disk = making::disk();
    std::string out = made ? std::string(TR(kParts[size_t(makes_.part)])) + " \xC2\xB7 " : std::string();
    const bool again = disk != making::Disk::good && (made || (!join_level_.empty() && making::kept(VariantArchive(join_level_))));
    if (again && disk == making::Disk::full) return out + TR("Your disk is full. This map is made again each time you play it.");
    if (again) return out + TR("Your game cannot write into its folder. This map is made again each time you play it.");
    return made ? out + TR("This map is made from your game files now. It happens only once.") : out;
  }

  // ---- why one cannot be made ----
  static std::string LevelWords(const bf::reborn::level_making::Trouble& t) {
    using bf::reborn::level_making::Reason;
    return t.reason == Reason::game_file ? TRF("A file of your game is missing or damaged: {}.", t.file)
           : t.reason == Reason::memory  ? std::string(TR("Your PC does not have enough free memory for this map."))
                                         : std::string(TR("Your game could not build the map from its game files."));
  }
  static std::string LevelTitle(const std::string& folder) {
    for (const LevelVariant& v : LevelVariants())
      if (folder == v.folder) return v.title;
    return folder;
  }

  // ---- before a join ----
  std::string join_level_, join_error_;  // the level of ours that is joined; why it cannot be had
  bool join_makes_ = false;              // it is made for this join
  // The folder of the level that a server plays, if it is one that this PC makes. Empty: the game has it, or it is not known.
  std::string LevelOf(const ServerInfo& sv) const {
    const bool own = pm_hosting_ && !pm_christmas_ && pm_editor_title_.empty() && benchmark::SceneSection().empty();
    const bool rush = own ? pm_mode_ == kPmRush : sv.rush;
    for (const bf::reborn::rush::Map& m : bf::reborn::rush::kMaps)
      if (sv.map == m.title && (rush || (m.own_sea && sv.map != bf::reborn::arran::kTitle))) return m.folder;  // the sea map has no other mode, whatever an older list says
    if (sv.map == bf::reborn::arran::kTitle) return ((own ? pm_mode_ == kPmLarge : sv.large) ? bf::reborn::arran::kLarge : bf::reborn::arran::kConquest).folder;
    if (own ? pm_mode_ == 1 : sv.air)
      for (const bf::reborn::air_levels::Island& i : bf::reborn::air_levels::kIslands)
        if (sv.map == i.title) return i.folder;
    return sv.map == bf::reborn::large_conquest::kTitle ? bf::reborn::large_conquest::kFolder : "";
  }
  void PrepareJoin(const ServerInfo& sv) {
    join_level_ = LevelOf(sv), join_error_.clear(), join_makes_ = false;
    PrepareLevel(join_level_, false);
  }
  // False: not yet, or the join has ended and its page says why. The game ends on a level that is not there.
  bool JoinLevelReady() {
    if (failed_) return false;
    const LevelNow now = PreparedLevel(join_level_);
    if (now == LevelNow::kFailed) {
      join_error_ = LevelWords(LevelTrouble(join_level_));
      REXLOG_WARN("BF join: {} cannot be made on this PC, so there is no join: {}", join_level_, bf::reborn::level_making::words(LevelTrouble(join_level_)));
      failed_ = true;
    }
    return now == LevelNow::kReady;
  }

  // ---- in a match ----
  // The words for the main menu, and out of the match (MissingMapTick shows them).
  void LeaveSaying(const std::string& text) {
    map_notice_.kind = "level", map_notice_.title = TR("Map not available"), map_notice_.text = text;
    open_ = true, lost_ = false;
    Leave();
  }
  // The next map is made while the result of the last round shows, behind everything else: at the change the server and all of its
  // players would make it at once. One that cannot be made is told before the change.
  double other_level_since_ = -1, levels_looked_ = -1;
  void LevelsTick() {
    if (MenuTime() - levels_looked_ < 0.5) return;
    levels_looked_ = MenuTime();
    if (!InMatch() || page_ == Page::kLeaving || !map_notice_.text.empty() || bf::reborn::menu_scene::mine()) return other_level_since_ = -1, (void)0;
    // What the server said last, in every mode (rush_state.h). Only Rush's own rules know that its round is over; of the others this game knows it.
    const bf::reborn::rush::View v = bf::reborn::rush::view();
    if (v.age > 6 || (v.state.on && !v.fresh())) return other_level_since_ = -1, (void)0;
    const std::string here = LastLevelFolder();
    const bool over = v.state.on ? v.state.winner != 0 : diagnostics::RoundOver();
    const bool same = v.state.on || here == v.state.level_is;  // the server is not on the next level already
    if (const std::string next = over && same ? v.state.next_level : std::string(); !next.empty() && next != here) {
      if (std::exchange(next_level_, next) != next) PrepareLevel(next, true);
      using bf::reborn::level_making::Reason;
      if (const auto trouble = PreparedLevel(next) == LevelNow::kFailed ? LevelTrouble(next) : bf::reborn::level_making::Trouble(); trouble && trouble.reason != Reason::memory) {
        REXLOG_WARN("BF join: the next map {} cannot be made on this PC: leaving before the change", next);
        LeaveSaying(TRF("The next map is {}. {} Your game left the match.", LevelTitle(next), LevelWords(trouble)));
        return;
      }
    } else if (next.empty()) {
      next_level_.clear();
    }
    // The state of what breaks goes over the network by numbers out of the level: with another level a wall stands for one player and
    // not for the other, and a station somewhere else. For some seconds at a change the server may be on the next one already.
    const uint32_t ours = LevelLoaded() && !over && same ? LevelSum(here) : 0;
    if (!ours || !v.state.level || ours == v.state.level) return other_level_since_ = -1, (void)0;
    if (other_level_since_ < 0) other_level_since_ = MenuTime();
    if (MenuTime() - other_level_since_ < 8) return;
    REXLOG_WARN("BF join: the server's {} is {:08x} and this game's {:08x}: they are not the same level, so this game leaves", here, v.state.level, ours);
    LeaveSaying(TR("This server plays another version of this map. Update your game, or ask the host to update."));
  }
  std::string next_level_;  // asked for already

  // ---- what they take on the disk (the last row of the graphics page) ----
  struct MadeMaps {
    std::atomic<bool> busy{false};
    std::atomic<int64_t> bytes{-1};  // not known yet
  };
  std::shared_ptr<MadeMaps> made_maps_ = std::make_shared<MadeMaps>();
  double made_maps_at_ = -100;
  // Every folder of the game that has some: this game's, and below it that of its server, of the other players and of the menu's picture.
  static std::vector<fs::path> LevelCaches(const fs::path& user) {
    std::vector<fs::path> out = {user / "cache"};
    std::error_code ec;
    for (fs::directory_iterator at(user, ec), end; !ec && at != end; at.increment(ec))
      for (const fs::path& cache : {at->path() / "cache", at->path() / "user" / "cache"})
        if (std::error_code none; fs::is_directory(cache / "levels", none)) out.push_back(cache);
    return out;
  }
  // On a thread of its own: a disk may sleep. `clear`: they go before, but for the one that is loaded.
  void LookAtMadeMaps(bool clear) {
    if (made_maps_->busy.exchange(true)) return;
    made_maps_at_ = MenuTime();
    std::thread([state = made_maps_, user = UserDir(), clear, loaded = InMatch() || InPause() ? LastLevelFolder() : std::string()] {
      namespace making = bf::reborn::level_making;
      try {
        const std::vector<fs::path> caches = LevelCaches(user);
        const std::uint64_t before = clear ? making::taken(caches) : 0;
        if (clear) making::clear(caches, loaded);
        const std::uint64_t now = making::taken(caches);
        if (clear) REXLOG_INFO("BF settings: the maps made on this PC are taken away: {} MB before, {} MB now", before / 1'000'000, now / 1'000'000);
        state->bytes = int64_t(now);
      } catch (const std::exception& e) {
        REXLOG_WARN("BF settings: the maps made on this PC: {}", e.what());
      }
      state->busy = false;
    }).detach();
  }
  SettingRow MadeMapsRow() {
    if (MenuTime() - made_maps_at_ > 3) LookAtMadeMaps(false);
    const int64_t bytes = made_maps_->bytes;
    SettingRow r{"", TRF("Maps made on this PC: {}", bytes < 0 ? std::string("...") : fmt::format("{} MB", (bytes + 999'999) / 1'000'000)),
                 TR("Some maps are made on this PC from your game files. They are made again when you play them.")};
    r.value = TR("Clear");
    if (bytes > 0) r.activate = [this] { LookAtMadeMaps(true); };
    else r.disabled = true;
    return r;
  }
