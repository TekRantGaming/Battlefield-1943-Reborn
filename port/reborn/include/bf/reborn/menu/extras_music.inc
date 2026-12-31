  // EXTRAS, the music and the story of the game (docs/r2d/extras.md; extras_page.inc has what is shared). The music is the
  // player's own: it is taken out of their game files at the first time a piece is played and kept in their cache.
  struct TrackOf {
    const char *title, *line, *file;
    int seconds;
    bf::reborn::media::GameMusic from;
  };
  static constexpr TrackOf kTracks[] = {
      {N_("Main theme"), N_("By Ian Livingstone, over the credits"), "main", 255,
       {"menu/main/mainmenu-00.fbrb", "Sound/Beach_Music/BMUS_USCreditsLoop_Wave.res", "streaming_sounds-00.fbrb", "Sound/Beach_Music/BMUS_USCreditsLoop_WaveDataSns_1.res"}},
      {N_("Menu theme"), N_("By Ian Livingstone, behind the main menu"), "menu", 117,
       {"menu/main/mainmenu-00.fbrb", "Sound/Beach_Music/BMUS_Menu_001_Wave.res", "streaming_sounds-00.fbrb", "Sound/Beach_Music/BMUS_Menu_001_WaveDataSns_1.res"}},
      {N_("Loading theme"), N_("While a map loads"), "loading", 122, {"levels/coral_sea/ui/multiplayer-00.fbrb", "Sound/Beach_Music/BMUS_JPLoadingLoop_Wave.res", nullptr, nullptr}},
      {N_("American radio"), N_("From the radios of the islands"), "radio_us", 515,
       {"levels/guadal_canal/reduced-level-00.fbrb", "Sound/Beach_Music/BMUS_RadioAmerican_Wave.res", "streaming_sounds-00.fbrb", "Sound/Beach_Music/BMUS_RadioAmerican_WaveDataSns_1.res"}},
      {N_("Japanese radio"), N_("From the radios of the islands"), "radio_jp", 683,
       {"levels/guadal_canal/reduced-level-00.fbrb", "Sound/Beach_Music/BMUS_RadioJapan_Wave.res", "streaming_sounds-00.fbrb", "Sound/Beach_Music/BMUS_RadioJapan_WaveDataSns_1.res"}},
      {N_("Battlefield radio"), N_("From the radios of the islands"), "radio_bf", 594,
       {"levels/guadal_canal/reduced-level-00.fbrb", "Sound/Beach_Music/BMUS_RadioBF_Wave.res", "streaming_sounds-00.fbrb", "Sound/Beach_Music/BMUS_RadioBF_WaveDataSns_1.res"}},
      {N_("The first seconds"), N_("Under the cards when the game starts"), "logos", 15, {"logomusic-00.fbrb", "sound/beach_sfx/ui/bsfx_ui_logos_01_wave.res", nullptr, nullptr}},
  };
  std::unique_ptr<bf::reborn::media::Tune> ex_tune_;
  std::shared_ptr<std::atomic<bf::reborn::media::Made>> ex_making_;  // the piece that comes out of the game's files now
  int ex_track_ = 0, ex_playing_ = -1;
  bool ex_no_track_ = false;
  float ex_turn_ = 0, ex_needle_ = 0, ex_level_ = 0;

  void MusicPlay(int i) {
    ex_tune_.reset(), ex_no_track_ = false;
    ex_playing_ = ex_track_ = (i + int(std::size(kTracks))) % int(std::size(kTracks));
    const TrackOf& t = kTracks[ex_playing_];
    REXLOG_INFO("BF extras: the music \"{}\"", t.title);
    ex_making_ = bf::reborn::media::make_music(game_dir_ ? game_dir_() : fs::path(), ExCache() / "music" / (std::string(t.file) + ".wav"), t.from);
  }
  void MusicTick() {
    using bf::reborn::media::Made;
    if (ex_making_ && ex_making_->load() != Made::kWorking) {
      if (ex_making_->load() == Made::kThere) {
        ex_tune_ = std::make_unique<bf::reborn::media::Tune>(ExCache() / "music" / (std::string(kTracks[ex_playing_].file) + ".wav"));
        ex_tune_->volume(ExGain());
      } else {
        ex_no_track_ = true;
      }
      ex_making_.reset();
    }
    if (ex_tune_ && ex_tune_->over() && ex_tune_->length() > 0) MusicPlay(ex_playing_ + 1);  // the next one, round and round
  }
  // On the gallery and the story: Menu (P) stops the music and lets it go on, when there is any.
  void MusicCue(std::vector<Cue>& cues) {
    if (ex_tune_) cues.push_back({kit::Button::kStart, ex_tune_->playing() ? TR("STOP THE MUSIC") : TR("MUSIC")});
  }
  void MusicKey(const Input& in) {
    if (in.start && ex_tune_) ex_tune_->play(!ex_tune_->playing());
  }

  // The record: it turns while it plays, and its needle lies on it as far in as the piece is.
  void MusicRecord(ImDrawList* d, const ImGuiIO& io, const Stage& st, ImVec2 c, float r, bool turns, float part) {
    const float dt = PanelStep(io);
    ex_turn_ = std::fmod(ex_turn_ + (turns ? dt * 3.49f : 0), 6.2831853f);  // 33 times a minute
    ex_needle_ += ((ex_tune_ ? 1.0f : 0.0f) - ex_needle_) * (1 - std::exp(-dt * 5));
    ex_level_ += ((turns && ex_tune_ ? ex_tune_->level() : 0) - ex_level_) * (1 - std::exp(-dt * 12));
    d->AddCircleFilled(ImVec2(c.x + st(3), c.y + st(7)), r + st(9), IM_COL32(0, 0, 0, 70), 96);
    d->AddCircleFilled(c, r + st(8), IM_COL32(58, 46, 33, 255), 96), d->AddCircle(c, r + st(8), IM_COL32(217, 207, 174, 60), 96, st(1.2f));
    d->AddCircleFilled(c, r, IM_COL32(17, 17, 15, 255), 96);
    for (int i = 0; i < 17; ++i) d->AddCircle(c, r * (0.42f + 0.034f * float(i)), IM_COL32(241, 234, 211, i % 4 == 0 ? 26 : 11), 72, 1.0f);
    for (const float side : {0.0f, 3.1415927f})  // light on the grooves stands still, a little livelier when it is loud
      for (int i = 0; i < 3; ++i) {
        const float half = 0.10f + 0.07f * float(i);
        d->PathLineTo(c), d->PathArcTo(c, r * 0.985f, side - 0.72f - half, side - 0.72f + half, 10), d->PathFillConvex(IM_COL32(241, 234, 211, int(7 + 14 * ex_level_)));
      }
    d->AddCircleFilled(c, r * 0.36f, kit::kStamp, 64), d->AddCircle(c, r * 0.36f, IM_COL32(0, 0, 0, 90), 64, st(1.2f)), d->AddCircle(c, r * 0.31f, IM_COL32(241, 234, 211, 120), 64, 1.0f);
    for (int i = 0; i < 5; ++i) {  // its label turns: the stars of the game's name around the hole
      const float at = ex_turn_ + float(i) * 1.2566371f;
      const ImVec2 s(c.x + std::cos(at) * r * 0.215f, c.y + std::sin(at) * r * 0.215f);
      ImVec2 star[10];
      for (int k = 0; k < 10; ++k) {
        const float ang = at + float(k) * 0.62831853f, q = r * (k % 2 ? 0.019f : 0.046f);
        star[k] = ImVec2(s.x + std::cos(ang) * q, s.y + std::sin(ang) * q);
      }
      d->AddConcavePolyFilled(star, 10, kit::kCream);
    }
    d->AddCircleFilled(c, r * 0.035f, IM_COL32(12, 12, 10, 255), 24);
    // the arm
    const ImVec2 foot(c.x + r * 1.10f, c.y - r * 0.86f);
    const float rest = 1.75f, on = 2.02f + 0.36f * std::clamp(part, 0.0f, 1.0f), ang = rest + (on - rest) * ex_needle_, len = r * 1.28f;
    const ImVec2 tip(foot.x + std::cos(ang) * len, foot.y + std::sin(ang) * len);
    d->AddLine(ImVec2(foot.x + st(2), foot.y + st(4)), ImVec2(tip.x + st(2), tip.y + st(4)), IM_COL32(0, 0, 0, 90), st(5));
    d->AddLine(foot, tip, IM_COL32(196, 188, 160, 255), st(4)), d->AddLine(foot, tip, IM_COL32(241, 234, 211, 160), st(1.2f));
    const ImVec2 along(std::cos(ang + 0.35f), std::sin(ang + 0.35f));
    d->AddLine(tip, ImVec2(tip.x + along.x * st(17), tip.y + along.y * st(17)), IM_COL32(217, 207, 174, 255), st(8));
    d->AddCircleFilled(foot, st(15), IM_COL32(74, 62, 46, 255), 32), d->AddCircle(foot, st(15), IM_COL32(217, 207, 174, 130), 32, st(1.2f)), d->AddCircleFilled(foot, st(5.5f), IM_COL32(217, 207, 174, 255), 24);
  }

  void MusicPage(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    NotePage("extras_music");
    const kit::Fonts& f = kit::GetFonts();
    ExHead(d, st, TR("MUSIC"), {}, 0, in);
    GfxText(d, f.ui, st(17), st.P(43, 0).x + kit::GameTextWidth(kit::GameFont::kHeadline, st(27), TR("MUSIC")) + st(22), st.P(0, 108).y, kit::glass::kInk2,
            TR("It goes on while you look through the gallery."), st(700));
    const int count = int(std::size(kTracks));
    const bool plays = ex_tune_ && ex_tune_->playing();
    if (in.prev_tab) MusicPlay(ex_track_ - 1), in.prev_tab = false;
    if (in.next_tab) MusicPlay(ex_track_ + 1), in.next_tab = false;
    const bool clicked = ExList(d, io, st, st.P(43, 141), st.P(478, 648), count, count, ex_track_, in, [&](int i, ImVec2 r0, ImVec2 r1, bool on) {
      const TrackOf& t = kTracks[i];
      const float my = (r0.y + r1.y) * 0.5f - st(1.5f), x = r0.x + st(58), end = r1.x - st(12);
      const ImU32 ink = on ? kit::kCream : kit::paper::kInk, soft = on ? IM_COL32(241, 234, 211, 220) : kit::paper::kInk2;
      const ImVec2 c(r0.x + st(31), my);
      if (i == ex_playing_ && (ex_tune_ || ex_making_)) {  // bars that go with the sound
        for (int k = 0; k < 4; ++k) {
          const float high = st(4) + st(16) * std::clamp(ex_level_ * (0.7f + 0.5f * std::sin(float(ImGui::GetTime()) * (7.0f + 2.3f * float(k)) + float(k) * 1.7f)), 0.0f, 1.0f);
          d->AddRectFilled(ImVec2(c.x - st(11) + float(k) * st(6), c.y + st(10) - high), ImVec2(c.x - st(7) + float(k) * st(6), c.y + st(10)), on ? kit::kCream : kit::kStamp);
        }
      } else {
        d->AddCircle(c, st(12), soft, 32, st(1.4f)), d->AddCircleFilled(c, st(4), soft, 20);
      }
      const std::string name = TR(t.title), time = ExTime(t.seconds);
      GfxTyped(d, st(12), end, my, soft, time, 0, true);
      const float room = end - x - st(58);
      GfxText(d, f.ui_bold, st(18), x, my - st(10), ink, name, room);
      GfxText(d, f.ui, st(13.5f), x, my + st(12), soft, TR(t.line), room);
    });
    // ---- the player
    const ImVec2 a = st.P(500, 141), b = st.P(1237, 648);
    ScenePanel(d, a, b, st.u, 214);
    const int shown = ex_playing_ >= 0 && (ex_tune_ || ex_making_) ? ex_playing_ : ex_track_;
    const TrackOf& t = kTracks[shown];
    const double length = ex_tune_ && ex_tune_->length() > 0 ? ex_tune_->length() : t.seconds, at = ex_tune_ ? ex_tune_->at() : 0;
    MusicRecord(d, io, st, ImVec2((a.x + b.x) * 0.5f - st(20), a.y + st(181)), st(146), plays, float(at / std::max(1.0, length)));
    const float x0 = a.x + st(34), x1 = b.x - st(34), ty = a.y + st(388);
    const std::string title = Upper(TR(t.title));
    const float cap = PanelCap(kit::GameFont::kHeadline, st(25), title, x1 - x0 - st(190));
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x0, ty - cap * 0.5f), kit::kCream, title);
    ExVolumeBar(d, io, st, x1 - st(150), ty, st(150));
    const std::string line = ex_no_track_ ? TR("Your game files do not have this piece.") : ex_making_ ? TR("It comes out of your game files") : TR(t.line);
    GfxText(d, f.ui, st(16.5f), x0, ty + st(30), ex_no_track_ ? kit::glass::kRed : kit::glass::kInk2, line, x1 - x0);
    const std::string now = ExTime(at), all = ExTime(length);
    const float tw = std::max(kit::TextWidth(f.typed, st(14.6f), now), kit::TextWidth(f.typed, st(14.6f), all)) + st(14), sy = ty + st(74);
    GfxTyped(d, st(13), x0, sy, kit::kCream, now), GfxTyped(d, st(13), x1, sy, kit::kCream, all, 0, true);
    float to = 0;
    if (ExSlide(d, io, st, ImVec2(x0 + tw, sy), ImVec2(x1 - tw, sy), float(at / std::max(1.0, length)), 0, 0, true, to) && ex_tune_) ex_tune_->seek(to * length);

    const bool same = ex_tune_ && ex_track_ == ex_playing_;
    Prompts(d, st, st.P(43, 662), {{kit::Button::kA, same && plays ? TR("PAUSE") : same ? TR("GO ON") : TR("PLAY")}, {kit::Button::kDpad, TR("10 SECONDS"), "Left"},
                                   {kit::Button::kLB, TR("BEFORE")}, {kit::Button::kRB, TR("NEXT")}, {kit::Button::kLT, TR("QUIETER")}, {kit::Button::kRT, TR("LOUDER")}, {kit::Button::kB, TR("BACK")}}, in, 15);
    if (in.accept || clicked) same ? ex_tune_->play(!plays) : MusicPlay(ex_track_);
    if (in.prev_tab) MusicPlay(ex_track_ - 1);  // by the prompts, with the mouse
    if (in.next_tab) MusicPlay(ex_track_ + 1);
    if (ex_tune_ && (in.left || in.right)) ex_tune_->seek(at + (in.right ? 10 : -10));
    if (in.page_up || in.page_down) ExVolume(ex_volume_ + (in.page_down ? 5 : -5));
    if (in.back) settings_.Save();
  }

  // ---- READ: the story of the game, in our own words. What it is told after stands on its last page.
  struct LeafOf {
    const char *tab, *title, *text, *picture;
  };
  static constexpr LeafOf kLeaves[] = {
      {N_("THE IDEA"), N_("A SMALL GAME, FEBRUARY 2009"),
       N_("On 5 February 2009 EA and DICE in Stockholm announced Battlefield 1943, together with Bad Company 2. The idea was simple. Take what people loved about Battlefield "
          "1942, the islands, the planes and the fight for the flags, and make a game of it that one downloads for about 15 dollars. No box and no campaign. Two sides, 24 "
          "players and three islands."),
       "maps/wake-day"},
      {N_("THE GAME"), N_("THREE SOLDIERS, THREE ISLANDS"),
       N_("The engine was Frostbite, known from Bad Company, so walls fell and trees broke. Each side had three soldiers: the Infantryman against tanks, the Rifleman with his rifle "
          "grenades, and the Scout with his long rifle and his dynamite. Wake Island, Guadalcanal and Iwo Jima came from the older games, made new. Health came back by "
          "itself, ammunition never ran out, and whoever held the right bunker could call an air raid."),
       "destruction"},
      {N_("THE LAUNCH"), N_("TOO MANY SOLDIERS, JULY 2009"),
       N_("The Xbox 360 got the game on 8 July 2009, the PlayStation 3 a day later. More people came than the servers could take. Many could not join, and statistics stood still, "
          "until EA and DICE added servers on the next day. The first day still had more than five million kills and 29 years of play. EA called it the fastest selling download "
          "game there had been, with 600,000 sold in about two weeks."),
       "fight"},
      {N_("CORAL SEA"), N_("43 MILLION KILLS"),
       N_("There was a fourth map, and it was locked. The players had to make 43 million kills together to open it. On the Xbox 360 that took five days, on the PlayStation 3 "
          "eight. Behind it was Coral Sea, with a mode of its own: Air Superiority, planes only, and one ring in the sky to hold. By May 2010 the game had sold one and a half "
          "million times."),
       "coral"},
      {N_("THE PC"), N_("THE VERSION THAT NEVER CAME"),
       N_("A version for the PC was promised from the first day on. It became late, then silent, and on 3 February 2011 it was cancelled, so that its people could work on "
          "Battlefield 3. In the same year EA said that the PlayStation 3 disc of Battlefield 3 would have 1943 on it. It was not on the disc, and those who had bought it got a "
          "voucher later."),
       "tank"},
      {N_("THE END"), N_("THE LAST ROUND, DECEMBER 2023"),
       N_("On 21 March 2023 EA said that Battlefield 1943 and both Bad Company games would leave the shops on 28 April. On 8 December 2023 the servers went off. A game that "
          "lived online alone was gone on that day, 14 years after it began."),
       "boats"},
      {N_("REBORN"), N_("THE ISLANDS ARE OPEN AGAIN"),
       N_("Its players did not leave it at that. In 2026 TekRantGaming and TRG Studios brought the game to the PC, out of each player's own copy, with servers of its own, bots, new "
          "ways to play and four players on one screen. Reborn is free, it is made by fans, and it has no ties to EA or DICE. Thank you for being here."),
       "dawn"},
      {N_("SOURCES"), N_("SOURCES AND THANKS"),
       N_("Told in our own words after EA's press release of 23 July 2009, Shacknews, GameSpot, Kotaku, Gamasutra, 1UP, Game Informer, MCV, VGC, PCGamesN, Game Rant and Wikipedia. "
          "The films under WATCH belong to the people who made them. The Internet Archive keeps the old ones for everybody, and lives on gifts: archive.org. The themes of the game "
          "are by Ian Livingstone."),
       "carrier"}};
  int ex_leaf_ = 0;
  double ex_leaf_at_ = -100;
  void ReadPage(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    NotePage("extras_read");
    const kit::Fonts& f = kit::GetFonts();
    std::vector<std::string> tabs;
    for (const LeafOf& l : kLeaves) tabs.push_back(TR(l.tab));
    if (const int to = ExHead(d, st, TR("READ"), tabs, ex_leaf_, in); to != ex_leaf_) ex_leaf_ = to, ex_leaf_at_ = ImGui::GetTime();
    const LeafOf& l = kLeaves[ex_leaf_];
    const ImVec2 a = st.P(43, 141), b = st.P(1237, 648);
    GfxSheet(d, st, a, b);
    const int first = d->VtxBuffer.Size;
    // a photograph
    const ImVec2 p0(a.x + st(38), a.y + st(52)), p1(p0.x + st(560), p0.y + st(315));
    d->AddRectFilled(ImVec2(p0.x - st(9), p0.y - st(5)), ImVec2(p1.x + st(12), p1.y + st(17)), IM_COL32(0, 0, 0, 60));
    d->AddRectFilled(ImVec2(p0.x - st(11), p0.y - st(11)), ImVec2(p1.x + st(11), p1.y + st(11)), IM_COL32(250, 246, 234, 255));
    PanelPicture(d, p0, p1, l.picture);
    const float x = p1.x + st(52), room = b.x - st(40) - x;
    std::string title = TR(l.title);
    const float title_h = OffTitle(d, title, st(25), ImVec2(x, a.y + st(50)), room, kit::paper::kInk);
    d->AddRectFilled(ImVec2(x, a.y + st(50) + title_h + st(16)), ImVec2(x + st(64), a.y + st(50) + title_h + st(20)), kit::kStamp);
    const std::string text = TR(l.text);
    const float top = a.y + st(50) + title_h + st(38), high = b.y - st(26) - top;
    float size = st(27);
    while (size > st(13) && kit::WrappedHeight(f.ui, size, text, room) > high) size *= 0.97f;
    kit::Wrapped(d, f.ui, size, ImVec2(x, top), kit::paper::kInk, text, room);
    GfxTyped(d, st(12.5f), p0.x - st(8), b.y - st(34), kit::paper::kInk2, fmt::format("{} / {}", ex_leaf_ + 1, std::size(kLeaves)));
    FadeFrom(d, first, PanelEase(float(ImGui::GetTime() - ex_leaf_at_) / 0.25f));
    std::vector<Cue> cues;
    if (ex_leaf_ + 1 < int(std::size(kLeaves))) cues.push_back({kit::Button::kA, TR("TURN THE PAGE")});
    MusicCue(cues);
    cues.push_back({kit::Button::kB, TR("BACK")});
    Prompts(d, st, st.P(43, 662), cues, in, 15);
    MusicKey(in);
    if (in.accept || in.right) ex_leaf_ = std::min(ex_leaf_ + 1, int(std::size(kLeaves)) - 1), ex_leaf_at_ = in.accept || in.right ? ImGui::GetTime() : ex_leaf_at_;
    if (in.left && ex_leaf_ > 0) --ex_leaf_, ex_leaf_at_ = ImGui::GetTime();
  }
