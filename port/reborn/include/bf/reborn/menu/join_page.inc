  // The screen of a join (docs/r2d/main-menu.md), in the look of the loading screen: the map that is loaded over the whole
  // window, and the steps along the foot. Classic shows the game's own loading picture, out of the player's files, and goes
  // over into the game's loading screen with the same picture. A match of Reborn Operations shows a photograph of the island
  // at the hour that is played there, until the level is in. A part of Reborn's menu class, after loading_page.inc.
  // BF_FEATURES_JOIN_SCREEN=0: Reborn's page with the rail and the card.

  enum class JoinHour { kOriginal, kDay, kDawn, kNight, kUndealt };  // kUndealt: Reborn Operations before the server has said it
  JoinHour join_hour_ = JoinHour::kOriginal;
  bool join_ctf_ = false;  // the server joined plays Capture the Flag
  bool join_rush_ = false;  // ... or Rush
  bool join_large_ = false;  // ... or Large Conquest
  LoadingArt join_now_, join_last_;
  double join_shown_at_ = -1;
  float join_bar_ = 0;

  static bool JoinScreenOn() {
    static const bool on = [] { const char* v = std::getenv("BF_FEATURES_JOIN_SCREEN"); return !v || *v != '0'; }();
    return on;
  }
  static JoinHour HourOf(const std::string& time) { return time == "night" ? JoinHour::kNight : time == "dawn" ? JoinHour::kDawn : JoinHour::kDay; }
  // A match of one's own, by its page. The round of Reborn Operations is dealt by the server, which says it (gm_host.cpp).
  JoinHour OwnHour() const {
    if (const std::string bench = benchmark::SceneSection(); !bench.empty()) return bench == "classic" ? JoinHour::kOriginal : JoinHour::kDay;
    if (pm_event_ == 1) return JoinHour::kNight;
    if (pm_event_ == 2) return JoinHour::kDawn;
    if (pm_event_ == 3) return !pm_status_.round_time.empty() ? HourOf(pm_status_.round_time) : JoinHour::kUndealt;
    if (!PmOwnWorld()) return JoinHour::kOriginal;
    return pm_time_ < 5 || pm_time_ >= 18.5f ? JoinHour::kNight : pm_time_ < 8 || pm_time_ >= 16.75f ? JoinHour::kDawn : JoinHour::kDay;
  }
  // As the server's listing says it: the round that is played there now.
  JoinHour HourOf(const ServerInfo& sv) const {
    return pm_hosting_ ? OwnHour() : sv.night ? JoinHour::kNight : sv.daybreak ? JoinHour::kDawn : sv.RebornOperations() ? JoinHour::kDay : JoinHour::kOriginal;
  }
  // The level is on its way: whether our page gives way now. It stays to the level's Loading complete, in a Classic match too
  // since 29 December 2026: the game's loading screen behind it has the same picture, and no words to read.
  bool JoinGivesWay() const {
    if (!JoinScreenOn() || tutorial_) return LoadingScreenShown() || MenuTime() - joining_load_at_ > 10;
    // Whatever goes wrong behind it, the player sees the game itself: a notice of the game's, no loading screen of the game's,
    // or a load that takes too long for a picture.
    const double t = MenuTime() - joining_load_at_ - (makes_total_ - makes_at_load_);  // a level that is made meanwhile takes its time
    const char* const why = LevelLoaded() ? "" : GameDialogsOpen() && t > 1 ? "a notice of the game's" : !LoadingScreenShown() && t > 10
                            ? "the game's loading screen has not come" : t > 25 ? "the level takes its time" : nullptr;
    if (why && *why) REXLOG_WARN("BF join: our loading screen gives way after {:.1f} s: {}", t, why);
    return why != nullptr;
  }

  void JoinArt(int map, JoinHour hour) {
    static constexpr const char* kHours[] = {"", "day", "dawn", "night", ""};
    const std::string name = kPmMapKeys[size_t(std::clamp(map, 0, kPmMaps - 1))];  // ours: the sea map of Rush and the Isle of Arran behind the five
    const fs::path pictures = ExecutableDir() / "data" / "loading";
    const fs::path photo = hour == JoinHour::kUndealt ? pictures / "storm.jpg"
                                                      : pictures / "maps" / (name + "-" + (hour == JoinHour::kOriginal ? "day" : kHours[int(hour)]) + ".jpg");
    const fs::path own = UserDir() / "cache" / "extracted" / "maps" / (name + ".png");
    std::error_code ec;
    const fs::path file = hour == JoinHour::kOriginal && fs::exists(own, ec) ? own : photo;
    if (file == join_now_.file) return;
    if (join_last_.texture) DropSlide(join_last_);
    if (join_now_.texture) join_last_ = std::move(join_now_);
    ReadArt(join_now_, file);
  }

  // The level that this game opened last, if that was for the match that is joined now.
  std::string LastOpenedLevel() const {
    const auto opened = bf::reborn::next_level::last();
    const double ago = std::chrono::duration<double>(std::chrono::steady_clock::now() - opened.at).count();
    return join_shown_at_ >= 0 && ago < ImGui::GetTime() - join_shown_at_ + 3 ? opened.folder : std::string();
  }

  // ---- a tip or two for the very match that is loaded ----
  int tip_ = 0;  // the first one of this join
  static std::vector<const char*> TipsFor(int map, JoinHour hour, bool ctf, bool air, bool rush, bool large) {
    if (rush) return {N_("Arm both M-COM Stations. The base falls when both have blown up."), N_("Hold the use key at a station to arm it. If you let go, you begin again."),
                      N_("An armed station sounds the alarm. A defender can still disarm it."), N_("Every attacker who dies costs a ticket. The defenders never run out."),
                      N_("When a base falls, the attackers get their tickets back and the next base opens."), N_("After the round the sides change.")};
    if (air) return {N_("Fly inside the ring to take it. Nobody holds it from the ground."), N_("Your plane comes back quickly here. Better a new one than a burning one."),
                     N_("Come out of the sun: whoever looks up at you sees nothing but light.")};
    if (ctf) return {N_("Press the use key to take the flag off a bot on your team."), N_("You can only score while your own flag is at home."),
                     N_("A dropped flag goes home by itself after a while. Stay near your own to bring it back sooner."),
                     N_("With the flag you can ride along in a jeep, but you cannot drive it.")};
    if (map == 4) return {N_("Hold Iwo Jima's airfield or Guadalcanal's village, and a bomber waits there."), N_("In the bomber the pilot drops the bombs. The second seat has the gun."),
                          N_("Every pier has a landing boat. Take your squad along to the next island."),
                          N_("This map is made for 64 players and war on a large scale: on foot, in tanks, in boats and in the air."),
                          N_("Both sides have twice the tickets of a normal match. A lost island can still be won back.")};
    std::vector<const char*> tips;
    if (map == kPmArran) {
      tips = {N_("From the battery on Goat Fell you see the whole bay. Somebody has to climb up there first."),
              N_("Two bridges cross the river, and beside each of them is a ford. Tanks get through both ways."),
              N_("A landing boat goes up the river as far as Glen Rosa."),
              N_("Three ways lead up to Brodick Castle: the road from the west, the one from the north, and the steep path from the beach.")};
      if (large) tips.push_back(N_("This map is made for 64 players and war on a large scale: on foot, in tanks, in boats and in the air."));
      return tips;
    }
    if (hour == JoinHour::kNight) tips = {N_("Lamps and headlights give a soldier away. Keep to the dark between them."), N_("At night every shot you fire shows where you are.")};
    if (hour == JoinHour::kDawn) tips = {N_("What hides you in the dark does not hide you when the sun is up."), N_("The light changes through the round, and so do the good places.")};
    for (const char* t : {N_("Hold more flags than the enemy, and their tickets run down."), N_("Your ammunition never runs out. Grenades and rockets come back after a moment."),
                          N_("Kill an enemy with your knife, bayonet, sword or wrench, and their dog tag is yours."), N_("Join a squad, and you can deploy beside your squad mates."),
                          N_("Out of the fight your wounds heal by themselves."), N_("Call in the bombers from an airfield's air raid bunker.")})
      tips.push_back(t);
    return tips;
  }
  void JoinTip(ImDrawList* d, const Stage& st, const std::vector<const char*>& tips, double now, float alpha) {
    if (tips.empty() || alpha <= 0) return;
    constexpr double kEach = 7;
    const kit::Fonts& f = kit::GetFonts();
    const double t = now - join_shown_at_, part = std::fmod(t, kEach);
    const std::string text = TR(tips[size_t(tip_ + int(t / kEach)) % tips.size()]);
    const float words = alpha * float(std::clamp(std::min(t < kEach ? 1.0 : part / 0.4, (kEach - part) / 0.3), 0.0, 1.0));
    const ImVec2 b = st.P(1232, 606);
    const float w = st(340), size = st(16), room = w - st(36), high = std::max(kit::WrappedHeight(f.ui, size, text, room), st(16) * 3);
    const ImVec2 a(b.x - w, b.y - high - st(52));
    d->AddRectFilled(a, b, Faded(IM_COL32(16, 18, 12, 205), alpha), st(6.67f));
    d->AddRect(a, b, Faded(IM_COL32(241, 234, 211, 40), alpha), st(6.67f), 0, 1.0f);
    kit::Spaced(d, f.typed, st(12.5f), ImVec2(a.x + st(18), a.y + st(13)), Faded(kit::kGold, alpha), Upper(TR("Good to know")), st(1.4f));
    kit::Wrapped(d, f.ui, size, ImVec2(a.x + st(18), a.y + st(38)), Faded(kit::glass::kInk, words), text, room);
  }

  // `at` is the step under way. With `error` the join has ended, and Back is offered; true when it was taken.
  bool JoinScreen(ImDrawList* d, ImGuiIO& io, const Input& in, int map, JoinHour hour, const std::string& heading, const std::string& where,
                  const std::vector<std::string>& steps, int at, const std::string& caption, const std::string& error, const char* leave) {
    kit::KeepColours keep(d);
    join_drawn_ = true;
    const double now = ImGui::GetTime();
    if (join_shown_at_ < 0) join_shown_at_ = now, join_bar_ = 0, join_known_ = false, ++tip_;
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 sz = io.DisplaySize;
    const auto ease = [](double t) { t = std::clamp(t, 0.0, 1.0); return float(t * t * (3 - 2 * t)); };
    JoinArt(map, hour);
    // ---- the map
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(9, 10, 8, 255));
    const bool there = SlideReady(join_now_);
    if (there && join_now_.at < 0) join_now_.at = now;
    const float in_now = there ? ease((now - join_now_.at) / (join_last_.texture ? 1.3 : 0.6)) : 0;
    if (join_last_.texture && in_now >= 1) DropSlide(join_last_);
    DrawArt(d, sz, join_last_, now, 1, 0.5f, 0.45f, 0, 0);
    DrawArt(d, sz, join_now_, now, in_now, 0.5f, 0.45f, map % 2 ? -1.0f : 1.0f, 0);
    const auto shade = [](int a) { return IM_COL32(9, 10, 7, a); };
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(sz.x, st.P(0, 130).y), shade(150), shade(90), shade(0), shade(0));
    d->AddRectFilledMultiColor(ImVec2(0, st.P(0, 360).y), sz, shade(0), shade(0), shade(230), shade(230));
    d->AddRectFilledMultiColor(ImVec2(0, st.P(0, 360).y), ImVec2(st.P(760, 0).x, sz.y), shade(0), shade(0), shade(0), shade(120));
    kit::Brand(d, st.P(35, 29), st.u);
    // ---- what is played, and where
    const bool failed = !error.empty();
    static constexpr const char* kMapWords[] = {
        N_("A thin ring of sand around a lagoon, and an airfield that both sides want."),
        N_("Long hills, jungle paths and the villages between them. Every ridge has seen a fight."),
        N_("Black sand, open ground, and the mountain that watches over all of it."),
        N_("No ground to hold. Climb, turn, and stay on the enemy's tail."),
        N_("A huge map with many islands. No flag is far for a pilot, and every pier has a boat."),
        N_("A chain of five small islands. Boats carry the attack from one to the next."),  // ours: the sea map of Rush
        N_("A red castle over the bay, a river with two bridges, and Goat Fell high above all of it.")};  // ours: the Isle of Arran
    const bool own_world = pm_hosting_ && !pm_event_ && hour != JoinHour::kOriginal;  // a custom match with its host's own weather
    // Air Superiority: the Coral Sea has nothing else, and an island has it as a level of its own.
    const std::string going = next_since_ >= 0 && !next_folder_.empty() ? next_folder_ : LastOpenedLevel();
    // Ours: Rush is a level of its own. Before the level is opened, the page of a match of one's own or the list says it.
    const bool own_page = pm_hosting_ && !pm_christmas_ && benchmark::SceneSection().empty();
    const bool rush = caption.empty() && (!going.empty() ? bf::reborn::rush::map_of(going) != nullptr : own_page ? pm_mode_ == kPmRush && pm_editor_title_.empty() : !pm_hosting_ && join_rush_);
    const bool air = map == 3 || (pm_hosting_ && !pm_christmas_ && benchmark::SceneSection().empty() ? pm_mode_ == 1 && pm_editor_title_.empty() : bf::reborn::air_levels::of_folder(going) != nullptr);
    // Large Conquest on a map whose name does not say so.
    const bool large = caption.empty() && map == kPmArran && !rush && (!going.empty() ? bf::reborn::arran::is_large(going) : own_page ? pm_mode_ == kPmLarge : !pm_hosting_ && join_large_);
    // Rush plays a map twice in a row: before the second round this says what the player does in it.
    const std::string second_round = rush && !failed ? bf::reborn::rush::second_round_words(going) : std::string();
    const std::string words = failed ? error
                              : !second_round.empty() ? second_round
                              : hour == JoinHour::kUndealt ? TR("Your server deals the round: the island, the hour and the weather.")
                              : air ? TR(kMapWords[3])
                              : own_world || rush || hour == JoinHour::kOriginal || (pm_hosting_ && pm_christmas_) ? TR(kMapWords[std::clamp(map, 0, int(std::size(kMapWords)) - 1)])
                              : hour == JoinHour::kNight ? TR("Lamps, headlights and gunfire are all the light there is. Look twice before you move.")
                              : hour == JoinHour::kDawn ? TR("The round begins at first light, and the weather turns as the day goes on.")
                                                        : TR("The island as you know it, under a new sky and over a new sea.");
    std::string mode = !caption.empty() ? caption
                             : pm_hosting_ && pm_christmas_ ? std::string(TR("Christmas event"))
                             : hour == JoinHour::kOriginal ? std::string(TR("Classic"))
                             : own_world ? std::string(TR("CUSTOM MATCH"))
                             : std::string(TR("Reborn Operations")) + (hour == JoinHour::kNight ? std::string(" \xC2\xB7 ") + TR("Night Ops")
                                                                       : hour == JoinHour::kDawn ? std::string(" \xC2\xB7 ") + TR("Daybreak") : std::string());
    // The benchmark's match is of our own too, and it plays none of the page's modes.
    // Somebody else's server: by its row in the list, or by its host's own word, which comes while the map loads.
    const bool plays_ctf = caption.empty() && map < 3 && !rush && (pm_hosting_ ? pm_mode_ == 3 && !pm_christmas_ && benchmark::SceneSection().empty() : ctf::HostSays() >= 0 ? ctf::HostSays() == 1 : join_ctf_);  // the host's word first: a server may mix the modes
    if (rush)
      mode += " \xC2\xB7 " + std::string(TR("Rush"));
    else if (plays_ctf)
      mode += " \xC2\xB7 " + std::string(TR("Capture the Flag"));
    else if (caption.empty() && air && map < 3)
      mode += " \xC2\xB7 " + std::string(TR("Air Superiority"));
    else if (large)
      mode += " \xC2\xB7 " + std::string(TR("Large Conquest"));
    const float in_words = ease((now - join_shown_at_) / 0.5), rise = st(10) * (1 - in_words);
    const auto ink = [&](ImU32 c) { return Faded(c, in_words); };
    const float x = st.P(48, 0).x, right = st.P(1232, 0).x, room = std::min(st(760), right - x);
    const float high = kit::WrappedHeight(f.ui, st(18), words, room);
    const float y2 = st.P(0, 628).y - high + rise;
    const std::string title = Upper(MapShown(heading));
    float cap = st(46);
    if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, title); w > room) cap *= room / w;
    const float y1 = y2 - st(17) - cap, y0 = y1 - st(27);
    d->AddRectFilled(ImVec2(x, y0 + st(1)), ImVec2(x + st(3), y0 + st(14)), ink(kit::kStamp));
    kit::Spaced(d, f.typed, st(13), ImVec2(x + st(11), y0), ink(failed ? IM_COL32(255, 128, 104, 255) : kit::kGold), Upper(mode), st(1.6f));
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x + st(2), y1 + st(2.5f)), ink(IM_COL32(0, 0, 0, 150)), title);
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x, y1), ink(kit::kCream), title);
    kit::Wrapped(d, f.ui, st(18), ImVec2(x + st(1), y2 + st(1)), ink(IM_COL32(0, 0, 0, 170)), words, room);
    kit::Wrapped(d, f.ui, st(18), ImVec2(x, y2), ink(IM_COL32(241, 234, 211, 235)), words, room);
    // The server's name stands at the right, over the end of the line.
    if (!where.empty() && !failed) {
      const float w = kit::SpacedWidth(f.typed, st(13), where, st(0.4f));
      if (w < right - x - st(40) && (room + w + st(40) < right - x || high < st(26))) {
        const float wx = right - w, wy = st.P(0, 632).y - st(13);
        if (wx > x + kit::TextWidth(f.ui, st(18), words) + st(30) || high > st(26))
          kit::Spaced(d, f.typed, st(13), ImVec2(wx, wy), ink(IM_COL32(241, 234, 211, 190)), where, st(0.4f));
      }
    }
    // What is played is known: whoever played it needs no card about it soon. The benchmark, the tutorial and the event get no tips.
    const bool plain = caption.empty() && !failed && !tutorial_ && hour != JoinHour::kUndealt && benchmark::SceneSection().empty() && !(pm_hosting_ && pm_christmas_);
    if (plain) {
      JoinTip(d, st, TipsFor(map, hour, plays_ctf, air, rush, large), now, in_words);
      if (at + 1 >= int(steps.size()) && !std::exchange(join_known_, true))
        CardUsed(rush ? "rush" : plays_ctf ? "ctf" : air ? "air" : map == 4 ? "large" : map == kPmArran ? "arran" : hour == JoinHour::kOriginal ? "classic" : "ops"), CardsKeep();
    }
    // ---- the steps: a piece of the line each, with its name under it
    const int n = std::max(1, int(steps.size()));
    const float gap = st(8), each = (right - x - gap * float(n - 1)) / float(n), ly0 = st.P(0, 658).y, ly1 = st.P(0, 661).y;
    // A level that is made meanwhile fills the piece of its step part by part (made_maps.inc).
    const float full_to = float(std::max(at, 0)) + (makes_.folder.empty() ? 0.0f : 0.2f * float(int(makes_.part) + 1));
    join_bar_ += std::max(0.0f, full_to - join_bar_) * std::min(1.0f, io.DeltaTime * 7);
    if (float(at) + 0.9f < join_bar_) join_bar_ = float(at);
    for (int i = 0; i < n; ++i) {
      const float a = x + (each + gap) * float(i), b = a + each;
      const bool done = i < at && !failed, under = i == at && !failed;
      d->AddRectFilled(ImVec2(a, ly0), ImVec2(b, ly1), IM_COL32(241, 234, 211, 52), st(1.5f));
      if (const float full = failed ? 0.0f : std::clamp(join_bar_ - float(i), 0.0f, 1.0f); full > 0.01f)
        d->AddRectFilled(ImVec2(a, ly0), ImVec2(a + each * full, ly1), kit::kGold, st(1.5f));
      if (under) {  // how long it takes is not known: a light runs along its piece
        const float t = float(std::fmod(now, 1.7) / 1.7), w = each * 0.34f, c = a - w + (each + 2 * w) * t;
        const float m0 = std::max(a, c - w * 0.5f), m1 = std::min(b, c + w * 0.5f);
        if (m1 > m0) {
          const float mid = std::clamp(c, m0, m1);
          const ImU32 no = Faded(kit::kGold, 0), full = kit::kGold;
          d->AddRectFilledMultiColor(ImVec2(m0, ly0), ImVec2(mid, ly1), no, full, full, no);
          d->AddRectFilledMultiColor(ImVec2(mid, ly0), ImVec2(m1, ly1), full, no, no, full);
        }
      }
      float size = st(13);
      const std::string& label = steps[size_t(i)];
      while (size > st(8) && kit::SpacedWidth(f.typed, size, label, st(0.4f)) > each) size -= st(0.5f);
      kit::Spaced(d, f.typed, size, ImVec2(a, st.P(0, 673).y), done ? IM_COL32(241, 234, 211, 150) : under ? IM_COL32(255, 246, 222, 255) : IM_COL32(241, 234, 211, 95), label, st(0.4f));
    }
    if (const std::string note = failed ? std::string() : MakingNote(); !note.empty()) {
      const float size = st(14), left = x + (each + gap) * float(std::clamp(at, 0, n - 1));
      kit::AddText(d, f.ui, size, ImVec2(std::max(x, std::min(left, right - kit::TextWidth(f.ui, size, note))), st.P(0, 692).y), IM_COL32(241, 234, 211, 205), note.c_str());
    }
    if (!leave) return false;
    Input pressed = in;
    const std::vector<Cue> cues = {{kit::Button::kB, Upper(leave)}};
    Prompts(d, st, ImVec2(right - PromptsWidth(st, cues, 13), st.P(0, 34).y), cues, pressed, 13);
    return pressed.back;
  }
  bool join_drawn_ = false, join_known_ = false;
  // Each frame, before anything is drawn (LoadingTick).
  void JoinTick() {
    if (!join_drawn_ && (!join_now_.file.empty() || join_shown_at_ >= 0)) DropSlide(join_now_), DropSlide(join_last_), join_shown_at_ = -1;
    join_drawn_ = false;
  }

  // ---- the server goes on to its next map ----
  // The game shows black, its own picture of that map by day, and black again. This screen lies over all three, with the hour
  // that is played there. BF_FEATURES_NEXT_MAP_SCREEN=0: the game's own.
  std::string next_played_;       // the folder of the level that is played, or was until now
  double next_since_ = -1, next_in_at_ = -1;
  std::string next_folder_;
  bool next_told_ = false;        // the hour is this level's
  JoinHour HourNow(double* answered_at) const {
    const world::Status s = world::Current();
    *answered_at = s.answered ? s.answered_at : -1;
    if (join_hour_ == JoinHour::kOriginal || s.classic) return JoinHour::kOriginal;
    if (s.daybreak) return JoinHour::kDawn;
    if (s.night_ops) return JoinHour::kNight;
    const float h = s.now.hour;
    return !s.now.day_night ? JoinHour::kDay : h < 5 || h >= 18.5f ? JoinHour::kNight : h < 8 || h >= 16.75f ? JoinHour::kDawn : JoinHour::kDay;
  }
  void NextMapTick(ImGuiIO& io) {
    static const bool on = [] { const char* v = std::getenv("BF_FEATURES_NEXT_MAP_SCREEN"); return !v || *v != '0'; }();
    if (!on || !JoinScreenOn() || bf::reborn::menu_scene::mine() || benchmark::PhaseNow() != benchmark::Phase::kIdle) return;
    const double loads = NextLevelLoads(), now = ImGui::GetTime();
    const auto opened = bf::reborn::next_level::last();
    if (loads < 0 && next_since_ < 0) {
      if (MenuDriverStage() == 5 && LevelLoaded()) next_played_ = LastLevelFolder();
      return;
    }
    if (loads >= 0 && next_since_ < 0) {
      next_since_ = now - loads, next_in_at_ = -1, next_folder_.clear(), next_told_ = false, makes_at_next_ = makes_total_;
      join_shown_at_ = -1;
    }
    if (loads < 0 && next_in_at_ < 0) next_in_at_ = now;
    // The level is in, the match has ended meanwhile, or it takes too long for a picture: the game's own screen.
    const double t = now - next_since_;
    const bool gone = MenuDriverStage() != 5, stuck = loads >= 0 && (t - (makes_total_ - makes_at_next_) > 40 || (t > 1 && GameDialogsOpen()));
    // The game's own Loading complete, with its picture by day, goes by behind this screen too (auto_join.cpp presses it).
    const double in = next_in_at_ >= 0 ? now - next_in_at_ : -1;
    const bool ready = in > 0.6 && (LevelLoaded() || in > 8 || (in > 1 && GameDialogsOpen()));
    if (gone || ready || stuck) {
      REXLOG_INFO("BF join: the next map's screen for {:.1f} s{}", t, gone ? ", the match ended" : stuck ? ": the load goes on without it" : "");
      if (stuck) return next_since_ = now + 1e6, (void)0;  // not again for this load
      next_since_ = -1;
      return;
    }
    if (t < 0) {  // given up for this load
      if (loads < 0) next_since_ = -1;
      return;
    }
    if (next_folder_.empty()) {
      const double ago = std::chrono::duration<double>(std::chrono::steady_clock::now() - opened.at).count();
      if (!opened.folder.empty() && (ago < t || (opened.folder != next_played_ && ago < t + 3))) {
        next_folder_ = opened.folder;
        REXLOG_INFO("BF join: the next map is {}, known {:.1f} s after its load began", next_folder_, t);
      }
    }
    static constexpr std::pair<const char*, int> kFolders[] = {{"wake", 0}, {"guadal", 1}, {"iwo", 2}, {"coral", 3}, {"large", 4}};
    int map = -1;
    const std::string base = next_folder_.empty() ? std::string() : MapPictureFolder(next_folder_);
    for (const auto& [word, index] : kFolders)
      if (base.find(word) != std::string::npos) map = index;
    if (const auto* r = bf::reborn::rush::map_of(next_folder_)) map = MapIndexOf(std::string(r->title));
    if (bf::reborn::arran::is_folder(next_folder_)) map = kPmArran;  // ("large" is in the name of one of its levels)
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const Stage st = StageOf(io);
    // The host's word on the new hour comes within a second: not the last round's hour first.
    double answered = -1;
    const JoinHour hour = HourNow(&answered);
    const bool told = hour == JoinHour::kOriginal || next_told_ || t > 4 || (answered >= 0 && world::Now() - answered < t - 0.4);
    next_told_ = told;
    if (map < 0 || !told) {
      d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(9, 10, 8, 255));
      kit::Brand(d, st.P(35, 29), st.u);
      return;
    }
    JoinScreen(d, io, Input{}, map, hour, kPmMapTitles[size_t(map)], joining_, {TR("The round is over"), TRF("Loading {}", MapShown(kPmMapTitles[size_t(map)]))}, loads < 0 ? 2 : 1, "", "", nullptr);
  }

  // While the server of a match of one's own starts, and the join to it: one row of steps for both.
  static std::vector<std::string> OwnSteps(const std::string& map) {
    return {TR("Starting your server"), TR("Preparing the map"), TR("Joining your match"), map.empty() ? std::string(TR("Loading the map")) : TRF("Loading {}", MapShown(map))};
  }
  std::string OwnMap() const {
    if (!pm_editor_title_.empty()) return pm_editor_title_;
    for (const char* t : kPmMapTitles)
      if (pm_status_.running && pm_status_.map == t) return t;  // which one the server has dealt
    return kPmMapTitles[PmMatchMaps().front()];
  }
  void OwnStarting(ImDrawList* d, ImGuiIO& io, Input& in, const std::string& error) {
    // Reborn Operations with several maps: which one it is comes with the hour.
    const JoinHour hour = OwnHour();
    const bool open = hour == JoinHour::kUndealt && PmMatchMaps().size() > 1;
    const std::string map = OwnMap();
    const int at = !makes_.folder.empty() ? 1 : !pm_status_.running ? 0 : pm_status_.state == "registered" ? 2 : 1;
    if (JoinScreen(d, io, in, MapIndexOf(map), hour, open ? std::string(TR("Reborn Operations")) : map, "", OwnSteps(open ? "" : map), at, error.empty() ? "" : TR("The match did not start"), error,
                   error.empty() ? TR("CANCEL") : TR("BACK")))
      in.back = true;
  }
  // Reborn's joining page: the same steps and words.
  void JoiningScreen(ImDrawList* d, ImGuiIO& io, const Input& in) {
    const int stage = MenuDriverStage();
    const std::string load = joining_map_.empty() ? std::string(TR("Loading the map")) : TRF("Loading {}", MapShown(joining_map_));
    if (tutorial_) {
      if (JoinScreen(d, io, in, 0, JoinHour::kOriginal, "Wake Island", "", {TR("Loading the training ground")}, 0, failed_ ? TR("The tutorial did not start") : TR("Training"),
                     failed_ ? TR("The training level did not load.") : "", failed_ ? TR("BACK") : nullptr))
        page_ = Page::kHelp, help_row_ = 0, tutorial_ = false;
      return;
    }
    std::vector<std::string> steps;
    int at = 0;
    // One's own server deals its first round while this game joins it already: the hour and the map as soon as it says them.
    if (pm_hosting_ && join_hour_ == JoinHour::kUndealt && OwnHour() != JoinHour::kUndealt) join_hour_ = OwnHour(), joining_map_ = OwnMap();
    const bool open = pm_hosting_ && join_hour_ == JoinHour::kUndealt && PmMatchMaps().size() > 1;
    if (pm_hosting_ && !queue_popup_) {
      steps = OwnSteps(open ? "" : joining_map_), at = stage == 5 ? 3 : makes_.folder.empty() ? 2 : 1;
    } else {
      if (queue_popup_) steps.push_back(TR("Waiting for a place"));
      else if (joined_from_start_) steps.push_back(TR("Starting the game"));
      if (join_makes_) steps.push_back(TR("Preparing the map"));  // a level of ours that is not there yet (made_maps.inc)
      const int base = int(steps.size());
      steps.push_back(TR("Connecting")), steps.push_back(TR("Joining the server")), steps.push_back(load);
      at = queue_popup_ || stage < 2 ? 0 : stage == 5 ? base + 2 : stage == 4 ? base + 1 : join_makes_ && !pending_.empty() && makes_.folder == join_level_ ? base - 1 : base;
    }
    if (JoinScreen(d, io, in, MapIndexOf(joining_map_), join_hour_, open ? std::string(TR("Reborn Operations")) : joining_map_.empty() ? "Battlefield 1943" : joining_map_, joining_, steps, at,
                   failed_ ? TR("The join did not go through") : "", !failed_ ? std::string() : !join_error_.empty() ? join_error_ : std::string(TR("Could not join the server. It may be full, or it stopped.")),
                   failed_ ? TR("BACK") : nullptr))
      page_ = Page::kMain, row_ = 1, bf1943::DropFailedJoin();
  }
