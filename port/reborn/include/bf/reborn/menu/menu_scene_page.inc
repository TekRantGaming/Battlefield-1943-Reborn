  // The main menu's live picture (menu_scene.h, docs/r2d/main-menu.md): a part of Reborn's menu class.

  // ---- in the program that draws it: a match of its own on this PC, as the benchmark's (HostBenchmarkMatch) ----
  bool scene_hosted_ = false;
  void HostSceneMatch() {
    if (scene_hosted_ || pm_hosting_ || !open_ || !(page_ == Page::kHome || page_ == Page::kMain)) return;
    if (!(pre_game_ ? bool(start_game_) : MenuDriverStage() == 1 || MenuDriverStage() == 2)) return;
    scene_hosted_ = true;
    const int port = bf1943::FreeLocalBackendPort();
    if (!port) {
      REXLOG_ERROR("BF menu scene: no port is free for its match");
      return;
    }
    bf1943::PrivateMatchOptions o;
    o.maps = {"custom:menu_scene"}, o.maps_dir = Cvar("bf_maps_dir");
    o.upnp = false, o.lan = true, o.local = true, o.listed = false;
    o.lan_port = port;
    o.port = bf::reborn::menu_scene::match_port();
    lan_switch_ = !pre_game_ && own_backend_ != "127.0.0.1";
    UseOwnBackend("127.0.0.1", o.lan_port);
    o.name = "Main menu";
    o.tick = TickRate();
    o.size = 24, o.bots = 5, o.tickets = 9999, o.time_limit = 0;
    o.weather_system = o.day_night = true;
    o.time = bf::reborn::menu_scene::kHour, o.day_minutes = 0;  // Daybreak's first light, and it stays
    o.cloud_cover = 0.22f, o.fog = 0.15f, o.ground_fog = 0.0f, o.wind = 0.15f;  // the low mist grew to half of the card's time, for next to nothing
    o.below_normal = true;
    o.extra = {{"--bf_menu_scene", "true"}, {"--bf_menu_scene_kit", std::to_string(bf::reborn::menu_scene::kit())}};
    if (const auto stands = bf::reborn::menu_scene::stands_file(true); !stands.empty()) o.extra.push_back({"--bf_menu_scene_stands", stands.string()});
    std::string why;
    if (!bf1943::StartPrivateMatch(o, &why)) {
      REXLOG_ERROR("BF menu scene: its match did not start: {}", why);
      return;
    }
    pm_tick_ = TickRate(), pm_pass_on_ = false, pm_lan_ = true;
    pm_editor_title_ = "Wake Island";
    pm_hosting_ = true, pm_joining_ = false, pm_started_at_ = ImGui::GetTime(), pm_read_at_ = -100;
    pm_status_ = {};
    pm_restarts_seen_ = 0, pm_rejoin_ = false;
    REXLOG_INFO("BF menu scene: its match is starting");
  }

  // ---- in the program with the menu ----
  bf::reborn::menu_scene::Kind SceneKind() {
    using Kind = bf::reborn::menu_scene::Kind;
    const Kind kind = SceneAsked();
    return kind == Kind::kLive && bf::reborn::menu_scene::refused() ? Kind::kStill : kind;
  }
  bf::reborn::menu_scene::Kind SceneAsked() {
    using Kind = bf::reborn::menu_scene::Kind;
    const std::string v = Cvar("bf_menu_scene_mode");
    if (!v.empty()) return v == "off" ? Kind::kOff : v == "still" ? Kind::kStill : v == "live" ? Kind::kLive : Kind::kOff;
    // A PC that needed more than a minute for it, twice in a row, has the picture (loading_page.inc).
    static const bool slow = std::atoi(settings_.Get("menu_scene_slow", "0").c_str()) >= 2;
    const Kind kind = bf::reborn::menu_scene::for_this_pc();
    return kind == Kind::kLive && slow ? Kind::kStill : kind;
  }
  // The class played the most (game_menu_career.inc); a rifleman before the first career.
  int SceneKit() { return std::clamp(std::atoi(settings_.Get("career_kit", "1").c_str()), 0, 2); }
  void MenuSceneTick() {
    namespace scene = bf::reborn::menu_scene;
    if (scene::mine()) return HostSceneMatch();
#if defined(BF_DEV_TOOLS)
    // BF_DEV_MENU_SCENE_HOST=<seconds> (tests): a LAN match is hosted from Home then, with the scene behind it.
    static const double host_at = [] { const char* v = std::getenv("BF_DEV_MENU_SCENE_HOST"); return v ? std::atof(v) : 0; }();
    static bool hosted = false;
    if (host_at > 0 && !hosted && page_ == Page::kHome && ImGui::GetTime() > host_at) hosted = true, SetEnv("BF_HOST_LAN_AT_START", "1");
#endif
    const int stage = MenuDriverStage();
    LoadingWatch(stage);
    scene::Now now;
    now.kind = SceneKind();
    // Behind the page of a join that failed it comes back already, so that the way to the menu is short.
    // Nothing of it stands beside a match, a join, a tutorial, a benchmark, or the making of the shaders. It begins behind the
    // startup cards and as soon as the game has left a match (stages 6 and 7): so much less is left to wait for. It stays while a
    // place in a full server is waited for.
    // A match of one's own counts as over while the way back is on the screen: its server ends only when the game's menu is there.
    const bool own_over = pm_hosting_ && pm_joining_ && ((page_ == Page::kLeaving && stage >= 6) || (page_ == Page::kMain && stage == 2));
    now.in_menus = open_ && (stage <= 2 || stage >= 6) && (page_ != Page::kJoining || (failed_ && stage == 6)) && page_ != Page::kShaders && (!pm_hosting_ || own_over) && ShadersPreparedForPlay() &&
                   benchmark::PhaseNow() == benchmark::Phase::kIdle && settings_.Get("launcher_setup", "") == "done" &&
                   !FitOn() && !FitWanted();  // nothing of it runs or loads while the settings are tried out
    // Behind every page: one that rested meanwhile came back over its kept picture, which looked like a second load.
    now.main_menu = now.in_menus && page_ != Page::kIntro && page_ != Page::kLeaving;
    now.kit = SceneKit();
    // Under the menu's music, and gone with the menu's own sounds.
    now.sound = Cvar("bf_menu_sounds") == "false" || ExtrasSounds() ? 0.0f : 0.45f * float(std::atof(Cvar("bf_master_volume").c_str()));
    now.resting = bf::reborn::resting_menu::resting();
    scene::picture_height(uint32_t(ImGui::GetIO().DisplaySize.y * ImGui::GetIO().DisplayFramebufferScale.y));
    scene::look(now);
  }

  // ---- the page: the list stays where it was, the rest is the picture's ----
  static ImU32 Faded(ImU32 c, float alpha) {
    return (c & ~IM_COL32_A_MASK) | (ImU32(float((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha + 0.5f) << IM_COL32_A_SHIFT);
  }
  static void FadeFrom(ImDrawList* d, int first, float alpha) {
    if (alpha >= 1) return;
    for (int i = first; i < d->VtxBuffer.Size; ++i) d->VtxBuffer[i].col = Faded(d->VtxBuffer[i].col, alpha);
  }

  // The menu's old backdrop until the scene is there, then the scene, shaded only where words stand on it. Behind the other
  // pages it is darker, softly from one to the other.
  float scene_dim_ = 0;
  float SceneBackdrop(ImDrawList* d, ImVec2 sz, const Stage& st) {
    const float shown = bf::reborn::menu_scene::shown();
    bool still = false;
    if (shown < 1) {
      const int first = d->VtxBuffer.Size;
      still = kit::DrawImageFile(d, bf::reborn::menu_scene::still(), ImVec2(0, 0), sz, false, false, 1920) ||
              kit::DrawImageFile(d, ExecutableDir() / "data" / "loading" / "menu.jpg", ImVec2(0, 0), sz, false, false, 1920);  // before its first
      if (!still) OldBackdrop(d, sz, st);
      FadeFrom(d, first, 1 - shown);
    }
    const auto shade = [&](int a) { return IM_COL32(12, 13, 9, int(float(a) * (still ? 1.0f : shown))); };
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(sz.x, st.P(0, 120).y), shade(120), shade(70), shade(0), shade(0));
    d->AddRectFilledMultiColor(ImVec2(0, st.P(0, 560).y), sz, shade(0), shade(0), shade(130), shade(130));
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(st.P(560, 0).x, sz.y), shade(110), shade(0), shade(0), shade(110));
    const bool page = page_ != Page::kHome && page_ != Page::kMain;
    scene_dim_ = std::clamp(scene_dim_ + ImGui::GetIO().DeltaTime * (page ? 4.0f : -4.0f), 0.0f, 1.0f);
    if (scene_dim_ > 0) {
      // Those that lay a shade of their own over the whole window need less of it.
      const bool own = page_ == Page::kServers || page_ == Page::kFriends || page_ == Page::kControls || page_ == Page::kCredits;
      const float t = scene_dim_ * scene_dim_ * (3 - 2 * scene_dim_);
      d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(13, 15, 10, int((own ? 50.0f : 118.0f) * t)));
    }
    if (still || shown > 0) bf::reborn::menu_scene::behind_frame = ImGui::GetFrameCount();
    return shown;
  }

  // A panel over a picture that moves: nothing of the old backdrop frosted under it.
  void ScenePanel(ImDrawList* d, ImVec2 a, ImVec2 b, float u, int alpha) {
    const float radius = 6.67f * u;
    for (int i = 4; i >= 1; --i) {
      const float g = float(i) * 3.2f * u;
      d->AddRectFilled(ImVec2(a.x - g * 0.5f, a.y - g * 0.15f + 5 * u), ImVec2(b.x + g * 0.5f, b.y + g + 5 * u), IM_COL32(8, 9, 6, 12), radius + g);
    }
    d->AddRectFilled(a, b, IM_COL32(24, 26, 18, alpha), radius);
    kit::Fibre(d, a, b, u, 0.05f, radius);
    d->AddRect(a, b, IM_COL32(241, 234, 211, 38), radius, 0, 1.0f);
    d->AddLine(ImVec2(a.x + radius, a.y + 1.0f), ImVec2(b.x - radius, a.y + 1.0f), IM_COL32(255, 250, 230, 46), 1.0f);
  }

  // Nobody has touched anything for a minute: the words go, and the beach has the window to itself. The first touch brings
  // them back and does nothing else.
  float scene_ui_ = 1;
  float SceneWords(ImGuiIO& io, float shown, Input& in) {
    constexpr double kAlone = 60;
    const double idle = std::min(std::chrono::duration<double>(std::chrono::steady_clock::now() - bf::reborn::resting_menu::last_touch()).count(),
                                 ImGui::GetTime() - load_over_at_);  // the time in the loading screen does not count
    const bool busy = quit_popup_ || steam_ask_ || steam_job_ || shown < 1 || !menu_error_.empty() && ImGui::GetTime() - menu_error_at_ < 8;
    const bool away = idle > kAlone && !busy;
    if (!away && scene_ui_ < 0.5f) in = {};
    scene_ui_ = std::clamp(scene_ui_ + io.DeltaTime * (away ? -0.5f : 4.0f), 0.0f, 1.0f);
    return scene_ui_;
  }

  // Who the soldier is: the player's name, large, beside him, and what he is.
  void ScenePlayer(ImDrawList* d, const Stage& st) {
    const kit::Fonts& f = kit::GetFonts();
    static const char* const kClasses[] = {N_("Infantry"), N_("Rifleman"), N_("Scout")};
    const std::string tag = clan::OwnTag(), name = (tag.empty() ? std::string() : "[" + tag + "] ") + settings_.Get("player_name", "Soldier");
    const std::string what = TR(kClasses[SceneKit()]);
    const float x = st.P(424, 0).x, room = st(330);
    float cap = st(30);
    if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, name); w > room) cap *= room / w;
    const float y = st.P(0, 545).y - cap;
    const ImU32 dark = IM_COL32(0, 0, 0, 150);
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x + st(1.5f), y + st(2)), dark, name);
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x, y), kit::glass::kInk, name);
    kit::Spaced(d, f.typed, st(12), ImVec2(x + st(2) + st(1), st.P(0, 556).y + st(1)), dark, what, st(0.4f));
    kit::Spaced(d, f.typed, st(12), ImVec2(x + st(2), st.P(0, 556).y), IM_COL32(241, 234, 211, 235), what, st(0.4f));
  }

  // The next event beside a picture that stands still: there the board has no numbers.
  void SceneEvent(ImDrawList* d, const Stage& st) {
    namespace event = bf::reborn::event_countdown;
    namespace scene = bf::reborn::menu_scene;
    const event::Phase phase = event::now().phase;
    // Wherever the board cannot be read: the picture that is kept has no figures. It goes as the live one comes.
    const float here = 1 - scene::shown();
    if (phase == event::Phase::kNone || here <= 0 || (loading_ == Loading::kGoes && load_by_scene_)) return;
    const int first = d->VtxBuffer.Size;
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 a = st.P(1010, 84), b = st.P(1237, 158);
    ScenePanel(d, a, b, st.u, 184);
    const float x = a.x + st(12), room = b.x - a.x - st(24);
    const auto line = [&](kit::GameFont font, float cap, float y, ImU32 ink, const std::string& t) {
      if (const float w = kit::GameTextWidth(font, cap, t); w > room) cap *= room / w;
      kit::GameText(d, font, cap, ImVec2(x, y), ink, t);
    };
    line(kit::GameFont::kHeadlineMedium, st(11), a.y + st(11), kit::glass::kInk2, Upper(event::title()));
    line(kit::GameFont::kHeadline, st(18), a.y + st(29), kit::glass::kInk, phase == event::Phase::kOn ? Upper(event::is_on()) : event::left());
    const std::string when = event::when() + " \xC2\xB7 " + event::your_time();
    kit::Spaced(d, f.typed, NpFit(f.typed, st(9.5f), when, room), ImVec2(x, a.y + st(55)), kit::glass::kInk2, when, 0);
    if (here < 1) FadeFrom(d, first, here);
  }

  // The band along the foot: how far the next rank is, and the server that Quick Play would take. True when that was clicked.
  bool SceneBand(ImDrawList* d, const Stage& st, bool online_ok, bool quiet) {
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 a = st.P(416, 585), b = st.P(1237, 659);
    ScenePanel(d, a, b, st.u, 184);
    bool clicked = false;
    const auto rule = [&](float x) {
      d->AddRectFilled(ImVec2(x, a.y + st(12)), ImVec2(x + std::max(1.0f, st(0.7f)), b.y - st(12)), kit::glass::kRule);
    };
    // ---- the way to the next rank
    {
      RankInsignia(d, st, ImVec2(a.x + st(40), (a.y + b.y) * 0.5f), st(52), Rank());
      const float x0 = a.x + st(80), x1 = a.x + st(372);
      const std::string score = Thousands((long long)CareerScore()) + " " + TR("score");
      const float sw = kit::SpacedWidth(f.typed, st(10), score, 0);
      const std::string rank = Upper(career::RankName(Rank()));
      float cap = st(17);
      if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, rank), room = x1 - x0 - sw - st(12); w > room) cap *= room / w;
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x0, a.y + st(14) + (st(17) - cap)), kit::glass::kInk, rank);
      kit::Spaced(d, f.typed, st(10), ImVec2(x1 - sw, a.y + st(19)), kit::glass::kInk2, score, 0);
      long long left = 0;
      const float progress = career::ToNext(CareerScore(), left);
      const ImVec2 t0(x0, a.y + st(39)), t1(x1, a.y + st(44));
      d->AddRectFilled(t0, t1, IM_COL32(241, 234, 211, 46), st(2.5f));
      if (progress > 0)
        d->AddRectFilled(t0, ImVec2(t0.x + std::max(st(5), (t1.x - t0.x) * std::clamp(progress, 0.0f, 1.0f)), t1.y), kit::kGreenBright, st(2.5f));
      const std::string next = Rank() < career::kTopRank ? TRF("{} points to {}", Thousands(left), career::RankName(Rank() + 1))
                                                         : std::string(TR("The top rank"));
      const std::string hours = TRF("{} h", int(CareerSeconds() / 3600)) + " " + TR("in the field");
      const float hw = kit::SpacedWidth(f.typed, st(10), hours, 0);
      const bool both = kit::SpacedWidth(f.typed, st(10), next, 0) + hw + st(14) <= x1 - x0;
      kit::Spaced(d, f.typed, NpFit(f.typed, st(10), next, x1 - x0), ImVec2(x0, a.y + st(52)), kit::glass::kInk2, next, 0);
      if (both) kit::Spaced(d, f.typed, st(10), ImVec2(x1 - hw, a.y + st(52)), kit::glass::kInk2, hours, 0);
    }
    rule(a.x + st(390));
    // ---- the server
    {
      std::vector<ServerInfo> keep;
      const ServerInfo* best = online_ok ? QuickPlayServer(keep) : nullptr;
      const ImVec2 s0(a.x + st(397), a.y + st(5)), s1(b.x - st(6), b.y - st(5));
      const float x0 = s0.x + st(10), x1 = s1.x - st(8);
      const bool hover = best && !quiet && ImGui::IsMouseHoveringRect(s0, s1);
      if (hover) d->AddRectFilled(s0, s1, IM_COL32(245, 241, 230, 22), st(4));
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = true;
      d->PushClipRect(ImVec2(x0, s0.y), ImVec2(x1, s1.y), true);
      const std::string top = best ? TR("The busiest server with room") : Sentence(TR("QUICK PLAY"));
      kit::Spaced(d, f.typed, NpFit(f.typed, st(10), top, x1 - x0), ImVec2(x0, a.y + st(13)), kit::glass::kInk2, top, 0);
      if (!best) {
        const std::string why = online_ok ? TR("No server has room right now") : TR("The server list is not reachable right now");
        kit::Wrapped(d, f.ui_bold, st(12), ImVec2(x0, a.y + st(29)), kit::glass::kInk, why, x1 - x0);
      } else {
        const std::string map = Upper(best->map.empty() ? std::string("Wake Island") : best->map);
        float cap = st(13);
        if (const float w = kit::GameTextWidth(kit::GameFont::kHeadlineMedium, cap, map); w > x1 - x0) cap *= (x1 - x0) / w;
        kit::GameText(d, kit::GameFont::kHeadlineMedium, cap, ImVec2(x0, a.y + st(31)), kit::glass::kInk, map);
        const std::string more = TRF("{}/{} players", best->players, best->max_players) +
                                 (best->ping_ms >= 0 ? " \xC2\xB7 " + TRF("{} ms", best->ping_ms) : std::string());
        const float mw = kit::SpacedWidth(f.typed, st(10), more, 0);
        kit::Spaced(d, f.typed, st(10), ImVec2(x1 - mw, a.y + st(52)), kit::glass::kInk2, more, 0);
        d->PushClipRect(ImVec2(x0, s0.y), ImVec2(x1 - mw - st(8), s1.y), true);
        kit::PixelText(d, f.ui, st(11), ImVec2(x0, a.y + st(51)), kit::glass::kInk, best->name.c_str());
        d->PopClipRect();
      }
      d->PopClipRect();
    }
    SceneEvent(d, st);
    // ---- who the soldier is, or what went wrong with a join, above the band
    if (menu_error_.empty() || ImGui::GetTime() - menu_error_at_ >= 8.0) ScenePlayer(d, st);
    else {
      const float w = std::min(b.x - a.x, kit::TextWidth(f.ui_bold, st(12.5f), menu_error_) + st(28));
      const ImVec2 e0(a.x, a.y - st(38)), e1(a.x + w, a.y - st(8));
      ScenePanel(d, e0, e1, st.u, 214);
      d->AddRectFilled(e0, ImVec2(e0.x + st(4), e1.y), kit::glass::kRed, st(3), ImDrawFlags_RoundCornersLeft);
      kit::PixelText(d, f.ui_bold, NpFit(f.ui_bold, st(12.5f), menu_error_, w - st(24)), ImVec2(e0.x + st(14), e0.y + st(7)), kit::glass::kInk,
                     menu_error_.c_str());
    }
    return clicked;
  }
