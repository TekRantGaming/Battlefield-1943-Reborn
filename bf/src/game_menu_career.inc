// The player's career in the menus (0.4.8.13, docs/STATS.md): Stats, Medals and "Your old stats".
// Included inside GameMenu (game_menu.cpp), before game_menu_progress.inc (Leaderboards and Achievements).
//
// Two careers, kept apart (a community vote, TekRantGaming, 21 Dec 2026): what is played on untouched Classic servers counts
// for Classic, everything else for Reborn. Both live on the Reborn servers (server/careers.py); this PC keeps a copy of them
// (careers.h Keep), for these pages and for matches played here without the internet. The ranks, postcards and stamps are
// the original game's (career_book.h), their pictures and words the player's own game files'.
// The records of the original game on PlayStation 3 and Xbox 360 (battlefield.rip's archive) can join Classic, by old name.

  // ---- a career from the backend

  struct ProgCard {
    bool found = false, kept = false, joined = false;  // joined: with old records, `own` is what was earned here
    std::string name;
    career::Values v, own;  // with the claimed old records, and (only with some) without them
    struct Claim {
      std::string platform, name, state;  // state: active, review, frozen, refused
    };
    std::vector<Claim> claims;
    std::map<std::string, std::pair<int, int>> places;  // board -> (place, of)
    static double Of(const career::Values& v, const std::string& k) {
      const auto it = v.find(k);
      return it == v.end() ? 0 : it->second;
    }
    static long long From(const career::Values& v, const std::string& k) {
      // The menus' own names for what several of the game's values say together.
      static const std::map<std::string, std::vector<const char*>> kSums = {
          {"seconds", {"time"}},
          {"captures", {"r_captures"}}, {"defends", {"r_defends"}}, {"botkills", {"r_botkills"}}, {"botdeaths", {"r_botdeaths"}},
          {"melee", {"r_melee"}}, {"repairs", {"r_repairs"}}, {"heals", {"r_heals"}}, {"assists", {"r_assists"}},
          {"streak", {"r_streak"}}, {"bottags", {"r_bottags"}}, {"tags", {"dogt", "r_bottags"}},
          {"as_infantry", {"c__sup_ko_g"}}, {"as_rifleman", {"c__ass_ko_g"}}, {"as_scout", {"c__spe_ko_g"}},
          {"plane_kills", {"c__Corsair_ki_g", "c__Zero_ki_g"}}, {"plane_time", {"c_Corsair__si_g", "c_Zero__si_g"}},
          {"tank_kills", {"c__Sherman_ki_g", "c__Chiha_ki_g"}}, {"tank_time", {"c_Sherman__si_g", "c_Chiha__si_g"}},
          {"jeep_kills", {"c__Willys_ki_g", "c__Kuregane_ki_g"}}, {"jeep_time", {"c_Willys__si_g", "c_Kuregane__si_g"}},
          {"boat_kills", {"c__boav_ki_g"}}, {"boat_time", {"c_boav__si_g"}}};
      double n = 0;
      if (k == "rounds") n = std::max(Of(v, "r_rounds"), Of(v, "wins") + Of(v, "losses"));
      else if (k == "headshots") {
        for (const auto& [key, x] : v)
          if (key.size() > 6 && key.compare(key.size() - 6, 6, "_hsh_g") == 0) n += x;
        n = std::max(n, Of(v, "r_headshots"));
      } else if (const auto s = kSums.find(k); s != kSums.end()) {
        for (const char* key : s->second) n += Of(v, key);
      } else n = Of(v, k);
      return (long long)(std::max(0.0, n) + 0.5);
    }
    long long Get(const std::string& k) const { return From(v, k); }
    long long Own(const std::string& k) const { return From(joined ? own : v, k); }
  };
  static long long JsonNumber(const std::string& obj, const char* key) {
    const std::string v = JsonField(obj, key);
    return v.empty() ? 0 : std::atoll(v.c_str());
  }
  // The object after "key":, whole (its own objects too), "" when it is not there.
  static std::string JsonPart(const std::string& s, const char* key) {
    const std::string k = std::string("\"") + key + "\": {";
    const size_t at = s.find(k);
    if (at == std::string::npos) return {};
    const size_t from = at + k.size() - 1;
    int deep = 0;
    bool text = false;
    for (size_t i = from; i < s.size(); ++i) {
      const char c = s[i];
      if (text) {
        if (c == '\\') ++i;
        else if (c == '"') text = false;
      } else if (c == '"') text = true;
      else if (c == '{') ++deep;
      else if (c == '}' && --deep == 0) return s.substr(from, i - from + 1);
    }
    return {};
  }
  static career::Values JsonValues(const std::string& obj) {
    career::Values v;
    for (size_t at = obj.find('"'); at != std::string::npos; at = obj.find('"', at)) {
      const size_t end = obj.find('"', at + 1);
      if (end == std::string::npos || end + 1 >= obj.size() || obj[end + 1] != ':') break;
      char* stop = nullptr;
      const double x = std::strtod(obj.c_str() + end + 2, &stop);
      if (std::isfinite(x)) v[obj.substr(at + 1, end - at - 1)] = x;
      at = size_t(stop - obj.c_str());
    }
    return v;
  }
  static ProgCard ParseCard(const std::string& reply) {
    ProgCard c;
    c.found = JsonField(reply, "found") == "true", c.kept = JsonField(reply, "kept") == "true";
    c.name = JsonField(reply, "name");
    const std::string own = JsonPart(reply, "own");
    c.v = JsonValues(JsonPart(reply, "values")), c.own = JsonValues(own), c.joined = !own.empty();
    if (const size_t at = reply.find("\"claims\": ["); at != std::string::npos) {
      const size_t end = reply.find(']', at);
      for (size_t a = reply.find('{', at); a != std::string::npos && a < end; a = reply.find('{', a + 1)) {
        const std::string one = reply.substr(a, reply.find('}', a) - a + 1);
        c.claims.push_back({JsonField(one, "platform"), JsonField(one, "name"), JsonField(one, "state")});
      }
    }
    const std::string places = JsonPart(reply, "places");
    for (const char* b : {"score", "kills", "kd", "captures", "headshots", "vk_plane", "vk_tank"}) {
      int place = 0, of = 0;
      if (const std::string t = JsonField(places, b); std::sscanf(t.c_str(), "%d:%d", &place, &of) == 2 && place > 0) c.places[b] = {place, of};
    }
    return c;
  }

  // One request at a time to the backend, on a worker; its last reply kept.
  struct ProgFetch {
    std::mutex mutex;
    std::string key, reply;  // what was asked (a name, a board), the reply to it
    bool ok = false, answered = false;
    int version = 0;         // counts the replies
    std::atomic<bool> busy{false};
    double asked_at = -100;
  };
  void ProgRun(ProgFetch& f, const std::string& key, std::function<bool(std::string&)> ask, double every) {
    bool same;
    {
      std::lock_guard lock(f.mutex);
      same = f.key == key;
    }
    if (f.busy.load() || (same && ImGui::GetTime() - f.asked_at < every)) return;
    f.asked_at = ImGui::GetTime();
    f.busy = true;
    if (!same) {
      std::lock_guard lock(f.mutex);
      f.key = key, f.reply.clear(), f.ok = false, f.answered = false, ++f.version;
    }
    std::thread([&f, key, ask] {
      std::string reply;
      const bool ok = ask(reply);
      {
        std::lock_guard lock(f.mutex);
        if (f.key == key) f.reply = reply, f.ok = ok, f.answered = true, ++f.version;
      }
      f.busy = false;
    }).detach();
  }
  // The careers are the main backend's, also while the game is signed in to a LAN match's own.
  std::string CareerBackend() const { return own_backend_.empty() ? std::string() : main_registry_.empty() && !main_host_.empty() ? main_host_ + ":18250" : main_registry_; }
  void ProgAsk(ProgFetch& f, const std::string& key, const std::string& request, double every) {
    ProgRun(f, key, [request, to = CareerBackend()](std::string& reply) { return RegistryRequest(request, reply, to); }, every);
  }
  ProgFetch prog_me_, prog_board_, prog_other_, prog_share_, prog_old_;

  static std::string JsonQ(const std::string& s) {
    std::string out = "\"";
    for (char c : s)
      if (c != '"' && c != '\\' && static_cast<unsigned char>(c) >= 32) out += c;
    return out + "\"";
  }

  // The player's own two careers, asked for every `every` seconds (0: again as soon as it can).
  struct MyCareer {
    bool answered = false, ok = false;  // the servers were asked; and they answered
    bool archive = false;               // old records can be claimed there
    bool local = false;                 // this PC's copy, with what was played here since: no answer from the servers
    bool known() const { return ok || local; }
    ProgCard set[2];                    // Classic, Reborn
  };
  MyCareer my_career_;
  int my_career_version_ = -1;
  const MyCareer& Career(double every = 15) {
    const std::string me = settings_.Get("player_name", ""), code = CareerCodeFor(me);
    if (!me.empty() && !code.empty() && AccountOnline())
      ProgRun(prog_me_, account::PublicHex(account::KeyFromCode(code)), [code, to = CareerBackend()](std::string& reply) {
#if defined(BF_DEV_TOOLS)
        // Ours (tests): the servers' answer out of a file.
        if (const char* file = std::getenv("BF_DEV_CAREER_FILE"); file && *file) {
          std::ifstream in(file, std::ios::binary);
          reply.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
          return reply.find("\"career_me\"") != std::string::npos;
        }
#endif
        return SignedRegistryRequest(code, "career_me", "both", reply, to) && reply.find("\"career_me\"") != std::string::npos;
      }, every);
    std::string reply, key;
    bool fresh = false, answers = false;
    {
      std::lock_guard lock(prog_me_.mutex);
      answers = prog_me_.ok, key = prog_me_.key;
      if (prog_me_.version != my_career_version_) {
        my_career_version_ = prog_me_.version;
        // No answer this time: what the servers said last stays on screen (or this PC's copy, below).
        const bool same = !prog_me_.key.empty() && prog_me_.answered && !prog_me_.ok && my_career_.known();
        static bool told = false;
        if (prog_me_.answered && !prog_me_.ok && !std::exchange(told, true)) REXLOG_INFO("BF career: no answer from the servers (\"{}\")", prog_me_.reply.substr(0, 80));
        if (!same) {
          my_career_ = {};
          my_career_.answered = prog_me_.answered, my_career_.ok = prog_me_.ok;
          if (prog_me_.ok) reply = prog_me_.reply, fresh = true;
        }
      }
    }
    if (key.empty() && !code.empty()) key = account::PublicHex(account::KeyFromCode(code));  // (nobody to ask)
    if (fresh) {
      const std::string sets[2] = {JsonPart(reply, "classic"), JsonPart(reply, "reborn")};
      for (int i = 0; i < 2; ++i) my_career_.set[i] = ParseCard(sets[i]);
      my_career_.archive = JsonField(reply, "archive") == "true";
      KeepCareer(key, sets);
    } else if (!answers && !key.empty() && (my_career_.answered || !AccountOnline()) && ImGui::GetTime() - kept_read_at_ > 5) {
      kept_read_at_ = ImGui::GetTime();  // a match hosted here writes them as it goes
      const fs::path dir = PrivateMatchUserDir();
      std::string kept[2];
      if (!dir.empty()) kept[0] = careers::Kept(dir, key, "classic"), kept[1] = careers::Kept(dir, key, "reborn");
      if (!kept[0].empty() || !kept[1].empty()) {
        for (int i = 0; i < 2; ++i) my_career_.set[i].v = JsonValues(JsonPart(kept[i], "values"));
        if (!std::exchange(my_career_.local, true)) REXLOG_INFO("BF career: this PC's copy is shown");
        fresh = true;
      }
    }
    if (!fresh) return my_career_;
    // The rank on Home and in the menus' corner: the higher of the two careers, kept for a start without the servers.
    const ProgCard& top = my_career_.set[my_career_.set[1].Get("score") > my_career_.set[0].Get("score")];
    const std::string score = std::to_string(top.Get("score"));
    const std::string seconds = std::to_string(top.Get("seconds"));  // the same career's
    if (settings_.Get("career_score", "0") != score || settings_.Get("career_seconds", "0") != seconds) {
      settings_.values["career_score"] = score, settings_.values["career_seconds"] = seconds;
      settings_.Save();
      REXLOG_INFO("BF career: Classic {} points, Reborn {}: rank {}", my_career_.set[0].Get("score"), my_career_.set[1].Get("score"), Rank());
    }
    // Ours: the class played the most, for the soldier in the main menu (menu_scene_page.inc).
    if (const long long i = top.Get("as_infantry"), r = top.Get("as_rifleman"), s = top.Get("as_scout"); i || r || s) {
      const std::string kit = r > i && r >= s ? "1" : s > i && s > r ? "2" : "0";
      if (settings_.Get("career_kit", "") != kit) settings_.values["career_kit"] = kit, settings_.Save();
    }
    return my_career_;
  }
  double kept_read_at_ = -100;
  std::string kept_sets_[2];
  // This PC's copy, from the servers' answer: not while a match hosted here writes it, nor while its results wait.
  void KeepCareer(const std::string& key, const std::string (&sets)[2]) {
    if ((sets[0] == kept_sets_[0] && sets[1] == kept_sets_[1]) || key.empty()) return;
    std::thread([key, a = JsonPart(sets[0], "values"), b = JsonPart(sets[1], "values")] {
      const fs::path dir = PrivateMatchUserDir();
      if (dir.empty() || PrivateMatchRuns() || careers::Leftovers(dir)) return;
      careers::Keep(dir, key, "classic", a), careers::Keep(dir, key, "reborn", b);
    }).detach();
    kept_sets_[0] = sets[0], kept_sets_[1] = sets[1];
  }
  double CareerScore() { return std::atof(settings_.Get("career_score", "0").c_str()); }
  double CareerSeconds() { return std::atof(settings_.Get("career_seconds", "0").c_str()); }
  int Rank() { return career::RankOf(CareerScore()); }  // 0 Recruit to 50

  static std::string Thousands(long long v) {
    std::string s = std::to_string(std::llabs(v)), out;
    for (size_t i = 0; i < s.size(); ++i) {
      if (i && (s.size() - i) % 3 == 0) out += ',';
      out += s[i];
    }
    return (v < 0 ? "-" : "") + out;
  }
  static std::string HoursMinutes(long long seconds) {
    const long long m = seconds / 60;
    if (m < 60) return TRF("{} min", m);
    return TRF("{} h {:02d} min", m / 60, int(m % 60));
  }
  static std::string KdText(long long kills, long long deaths) {
    if (!kills && !deaths) return "\xE2\x80\x94";
    return fmt::format("{:.2f}", double(kills) / double(std::max(1LL, deaths)));
  }
  static constexpr const char* kMonthNames[] = {N_("JAN"), N_("FEB"), N_("MAR"), N_("APR"), N_("MAY"), N_("JUN"),
                                                N_("JUL"), N_("AUG"), N_("SEP"), N_("OCT"), N_("NOV"), N_("DEC")};
  static std::tm LocalTime(std::time_t t) {
    std::tm at{};
#if defined(_WIN32)
    localtime_s(&at, &t);
#else
    localtime_r(&t, &at);
#endif
    return at;
  }
  static std::string DayText(long long t) {  // "12 DEC 2026"
    if (t <= 0) return {};
    const std::tm at = LocalTime(std::time_t(t));
    return fmt::format("{} {} {}", at.tm_mday, TR(kMonthNames[at.tm_mon % 12]), at.tm_year + 1900);
  }

  // ---- drawing shared by the career's pages

  // A thin bar from a to b, `p` of it filled.
  static void ProgBar(ImDrawList* d, ImVec2 a, ImVec2 b, float p, ImU32 fill = kit::kGreen, ImU32 back = IM_COL32(34, 36, 27, 34)) {
    d->AddRectFilled(a, b, back);
    if (p > 0) d->AddRectFilled(a, ImVec2(a.x + (b.x - a.x) * std::clamp(p, 0.0f, 1.0f), b.y), fill);
  }
  // A section label on the paper with its rule under it.
  void PaperLabel(ImDrawList* d, const Stage& st, ImVec2 at, float w, const std::string& t, const std::string& right = {}) {
    const kit::Fonts& f = kit::GetFonts();
    kit::Spaced(d, f.typed, st(8.5f), at, kit::kInkSection, t, st(2.4f));
    if (!right.empty())
      kit::Spaced(d, f.typed, st(8.5f), ImVec2(at.x + w - kit::SpacedWidth(f.typed, st(8.5f), right, st(2.4f)), at.y),
                  kit::kInkSection, right, st(2.4f));
    d->AddRectFilled(ImVec2(at.x, at.y + st(15)), ImVec2(at.x + w, at.y + st(16.5f)), kit::kInk);
  }
  // Text made smaller until it fits `w`.
  void FitText(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const std::string& t, float w) {
    kit::AddText(d, f, NpFit(f, size, t, w), at, col, t.c_str());
  }
  // The prompts at the foot, smaller when they would reach the version's plate.
  void FitPrompts(ImDrawList* d, const Stage& st, const std::vector<Cue>& cues, Input& in) {
    float size = 15;
    while (size > 9 && PromptsWidth(st, cues, size) > st(kit::WatermarkOn() ? 800.0f : 920.0f)) size -= 0.5f;
    Prompts(d, st, st.P(48, 662), cues, in, size);
  }
  // The playtest's note (TekRantGaming, 22 Dec 2026: "we are still in playtesting the stats are not final and could be
  // reset at anytime to account for testing or issues until we are out of playtesting"): one line over the switch on
  // every page of the stats, and full screen each time a player opens them (their ruling of 1 Dec 2026). Moving between
  // those pages does not show it again; A, B or a click carries on. bf_playtest_stats_notice, off with the playtest stamp.
  void PlaytestLine(ImDrawList* d, const Stage& st) {
    if (!kit::StatsNoticeOn()) return;
    const kit::Fonts& f = kit::GetFonts();
    const std::string head = TR("PLAYTEST"), text = TR("Stats are not final and can be reset at any time until the playtest ends.");
    float size = 14.5f, w = 0, hw = 0;
    for (;; size -= 0.5f) {  // longer languages
      hw = kit::SpacedWidth(f.typed, st(size * 0.8f), head, st(2));
      w = st(16) + hw + st(12) + kit::TextWidth(f.ui, st(size), text) + st(12);
      if (size <= 9 || w <= st(552)) break;
    }
    const ImVec2 b = st.P(1232, 101), a(b.x - w, st.P(0, 78).y);
    d->AddRectFilled(a, b, kit::kPaperCard);
    d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
    const float mid = (a.y + b.y) * 0.5f;
    kit::Spaced(d, f.typed, st(size * 0.8f), ImVec2(a.x + st(16), mid - st(size * 0.8f) * 0.6f), kit::kStamp, head, st(2));
    kit::AddText(d, f.ui, st(size), ImVec2(a.x + st(16) + hw + st(12), mid - st(size) * 0.76f), kit::kInk, text.c_str());
  }
  bool stats_warn_popup_ = false, stats_warned_ = false;
  void StatsWarnTick() {
    const bool stats = page_ == Page::kStats || page_ == Page::kMedals || page_ == Page::kLeaderboards;
    // Achievements stay through a reset, and an old record is added from the stats: neither raises it or ends the visit.
    const bool visit = stats || page_ == Page::kAchievements || page_ == Page::kOldStats;
    if (stats && open_ && !stats_warned_ && kit::StatsNoticeOn()) {
      stats_warn_popup_ = stats_warned_ = true;
      REXLOG_INFO("BF stats: the playtest's note shown (page {})", int(page_));
    }
    if (!visit || !open_) stats_warn_popup_ = stats_warned_ = false;
  }
  void StatsWarnPopup(ImDrawList* d, ImGuiIO& io, Input in) {
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(10, 12, 8, 238));
    const std::string text = TR("We are still in playtesting. Your stats, ranks and medals are not final. They can be reset at any time, for "
                                "testing or to fix problems, until the playtest ends.");
    const float w = st(820), h = st(272) + kit::WrappedHeight(f.ui, st(26), text, w);
    const ImVec2 a(st.P(190, 0).x, st.P(0, 360).y - h * 0.5f), b(st.P(1090, 0).x, st.P(0, 360).y + h * 0.5f);
    {
      kit::Turn turn(d, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), -0.3f);
      kit::Paper(d, a, b, st.u);
      kit::Tape(d, ImVec2((a.x + b.x) * 0.5f, a.y), st(130), st(28), -3);
      kit::Spaced(d, f.typed, st(14), ImVec2(a.x + st(40), a.y + st(40)), kit::kStamp, TR("PLAYTEST \xC2\xB7 STATS AND LEADERBOARDS"), st(2));
      kit::Heading(d, st(56), ImVec2(a.x + st(38), a.y + st(66)), kit::kInk, TR("STATS ARE NOT FINAL"), st(2), w);
      kit::Wrapped(d, f.ui, st(26), ImVec2(a.x + st(40), a.y + st(136)), kit::kInkSoft, text, w);
    }
    const ImVec2 c0(a.x + st(40), b.y - st(96)), c1(a.x + st(300), b.y - st(40));
    const bool hover = ImGui::IsMouseHoveringRect(c0, c1);
    d->AddRectFilled(ImVec2(c0.x, c0.y + st(5)), ImVec2(c1.x, c1.y + st(5)), kit::kGreenShadow);
    d->AddRectFilled(c0, c1, kit::kGreen);
    const char* label = TR("Continue");
    const float tw = kit::TextWidth(f.ui_bold, st(24), label);
    kit::AddText(d, f.ui_bold, st(24), ImVec2((c0.x + c1.x - tw) * 0.5f, (c0.y + c1.y) * 0.5f - st(17)), IM_COL32(255, 255, 255, 255), label);
    if (in.accept || in.back || (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) {
      stats_warn_popup_ = false;
      REXLOG_INFO("BF stats: the playtest's note closed");
    }
  }
  // Classic | Reborn, at the top right of Stats, Medals and Leaderboards; X or a click switches it.
  int career_set_ = 0;
  bool SetSwitch(ImDrawList* d, const Stage& st, const Input& in) {
    const kit::Fonts& f = kit::GetFonts();
    const int before = career_set_;
    const float y0 = st.P(0, 110).y, y1 = st.P(0, 146).y, w = st(118);
    const float x1 = st.P(1232, 0).x;
    for (int i = 0; i < 2; ++i) {
      const ImVec2 a(x1 - w * float(2 - i), y0), b(a.x + w, y1);
      const bool on = i == before, over = ImGui::IsMouseHoveringRect(a, b);
      d->AddRectFilled(a, b, on ? kit::kPaperLight : over ? IM_COL32(52, 54, 44, 240) : IM_COL32(24, 25, 20, 225));
      if (on) d->AddRectFilled(ImVec2(a.x, b.y - st(4)), b, kit::kStamp);
      const std::string t = i ? "REBORN" : "CLASSIC";  // names: the same in every language
      const float s = st(14), tw = kit::SpacedWidth(f.ui_bold, s, t, st(1.4f));
      kit::Spaced(d, f.ui_bold, s, ImVec2((a.x + b.x - tw) * 0.5f, (a.y + b.y) * 0.5f - s * 0.76f), on ? kit::kInk : kit::kKhakiText, t, st(1.4f));
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) career_set_ = i;
    }
    if (in.x) career_set_ = 1 - before;
    if (career_set_ != before) REXLOG_INFO("BF career: {} shown", career_set_ ? "Reborn" : "Classic");
    return career_set_ != before;
  }
  // What the chosen set is, or for a player without a protected name what that means, left of the switch.
  void SetNote(ImDrawList* d, const Stage& st, bool own) {
    PlaytestLine(d, st);
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 a = st.P(560, 104), b = st.P(982, 152);
    const bool warn = own && AccountOnline() && !NameProtected();
    const std::string t = warn ? TR("Your stats are kept for 30 days. Protect your name to keep them longer and to be on the leaderboards.")
                          : career_set_ ? TR("Counted on every server that is not an untouched Classic one: Reborn Operations, customised servers, events.")
                                        : TR("Counted on untouched Classic servers, with the original game's points, ranks and medals.");
    if (warn) {
      d->AddRectFilled(a, b, kit::kPaperCard);
      d->AddRectFilled(a, ImVec2(a.x + st(5), b.y), kit::kStamp);
    }
    const float x = a.x + st(16), wrap = b.x - x - st(12);
    float size = st(13);
    while (size > st(8) && kit::WrappedHeight(f.ui, size, t, wrap) > b.y - a.y - st(4)) size -= st(0.5f);
    kit::Wrapped(d, f.ui, size, ImVec2(x, (a.y + b.y - kit::WrappedHeight(f.ui, size, t, wrap)) * 0.5f), warn ? kit::kInk : kit::kKhakiText, t, wrap);
  }
  // A postcard's or stamp's picture (the game's own, 2 to 1) over a..b; one not earned yet stays dark.
  void AwardPicture(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b, const career::Award& w, bool got) {
    d->AddRectFilled(ImVec2(a.x + st(1), a.y + st(2)), ImVec2(b.x + st(1), b.y + st(2)), IM_COL32(0, 0, 0, 70));
    if (!kit::Art(d, career::AwardArt(w).c_str(), a, b, true, got ? IM_COL32(255, 255, 255, 255) : IM_COL32(120, 118, 108, 150))) {
      const kit::Fonts& f = kit::GetFonts();
      d->AddRectFilled(a, b, got ? kit::kGreen : kit::kPaperDim);
      const std::string t = career::AwardName(w);
      const float s = NpFit(f.ui_bold, (b.y - a.y) * 0.3f, t, b.x - a.x - st(6));
      kit::AddText(d, f.ui_bold, s, ImVec2((a.x + b.x - kit::TextWidth(f.ui_bold, s, t)) * 0.5f, (a.y + b.y) * 0.5f - s * 0.7f), got ? kit::kCream : kit::kInkSection, t.c_str());
    }
    d->AddRect(a, b, kit::kBorder, 0, 0, 1.0f);
  }
  static const char* PlatformName(const std::string& p) { return p == "xbox" ? "Xbox 360" : "PlayStation 3"; }
  bool OldStatsOpen(const MyCareer& m) const {  // a platform is still free
    int have = 0;
    for (const auto& c : m.set[0].claims) have += c.state != "refused";
    return m.ok && m.archive && have < 2;
  }

  // ======================================================== Stats

  void StatsPage(ImDrawList* d, ImGuiIO& io, const Input& in_raw) {
    NotePage("stats and rewards");
    Input in = in_raw;
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    MenuChrome(d, io, st, OnlineStatus(online_ok), online_ok);
    const MyCareer& m = Career();
    const bool old = OldStatsOpen(m), protect = AccountOnline() && !NameProtected();
    std::vector<Cue> cues = {{kit::Button::kX, "CLASSIC / REBORN"}, {kit::Button::kY, TR("MEDALS")}};
    if (old && !career_set_) cues.push_back({kit::Button::kA, TR("ADD YOUR OLD STATS")});
    if (protect) cues.push_back({kit::Button::kStart, TR("PROTECT YOUR NAME")});
    cues.push_back({kit::Button::kLB, TR("ACHIEVEMENTS")}), cues.push_back({kit::Button::kRB, TR("LEADERBOARDS")});
    cues.push_back({kit::Button::kB, TR("BACK")});
    FitPrompts(d, st, cues, in);
    MenuFoot(d, st);
    SetSwitch(d, st, in);
    const ProgCard& c = m.set[career_set_];
    const bool known = m.known();
    const double score = known ? double(c.Get("score")) : CareerScore();
    const int rank = career::RankOf(score);
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim,
                m.local          ? TR("STATS & REWARDS \xC2\xB7 THIS PC'S COPY, NO CONNECTION TO THE REBORN SERVERS")
                : !AccountOnline() ? TR("STATS & REWARDS \xC2\xB7 OFFLINE")
                : known          ? TR("STATS & REWARDS \xC2\xB7 COUNTED BY THE REBORN SERVERS")
                : m.answered     ? TR("THE SERVERS ARE NOT REACHABLE RIGHT NOW")
                                 : TR("ASKING THE SERVERS..."),
                st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, TR("SERVICE RECORD"));
    SetNote(d, st, true);

    // ---- the soldier: portrait, insignia, rank, the next one, the ladder, time in the field
    {
      const ImVec2 a = st.P(48, 159), b = st.P(361, 640);
      kit::PaperArt(d, a, b);
      d->PushClipRect(a, b, true);
      kit::ArtAt(d, "portrait_us_rifleman", ImVec2(a.x - st(4), a.y + st(19) + st(100)), st(200));
      d->PopClipRect();
      RankInsignia(d, st, ImVec2(b.x - st(62), a.y + st(57)), st(84), rank);
      const float tx = a.x + st(133), tw = b.x - tx - st(10);
      kit::Spaced(d, f.typed, st(8.5f), ImVec2(tx, a.y + st(107)), kit::kInkSection, TRF("RANK {}", rank), st(2.4f));
      FitText(d, f.ui_bold, st(20), ImVec2(tx, a.y + st(118)), kit::kInk, career::RankName(rank), tw);
      std::string who = settings_.Get("player_name", TR("Soldier"));
      if (const std::string tag = settings_.Get("clan_tag", ""); !tag.empty()) who += "  \xC2\xB7  [" + tag + "]";
      FitText(d, f.ui, st(11.5f), ImVec2(tx, a.y + st(145)), kit::kInkFaint, who, tw);
      float y = a.y + st(226);
      const float x0 = a.x + st(17), x1 = b.x - st(17);
      long long left = 0;
      const float p = career::ToNext(score, left);
      if (rank < career::kTopRank) {
        const std::string to = TRF("{} TO GO", Thousands(left));
        const float lw = kit::SpacedWidth(f.typed, st(8.5f), to, st(1.6f));
        kit::Spaced(d, f.typed, st(8.5f), ImVec2(x1 - lw, y), kit::kInkSection, to, st(1.6f));
        std::string next = TRF("Next: {}", career::RankName(rank + 1));
        if (kit::SpacedWidth(f.typed, st(8.5f), next, st(1.6f)) > x1 - x0 - lw - st(10)) next = career::RankName(rank + 1);  // a long one
        kit::Spaced(d, f.typed, NpFit(f.typed, st(8.5f), next, x1 - x0 - lw - st(10), st(1.6f)), ImVec2(x0, y), kit::kInkSection, next, st(1.6f));
      } else {
        kit::Spaced(d, f.typed, st(8.5f), ImVec2(x0, y), kit::kInkSection, TR("THE HIGHEST RANK"), st(2.4f));
      }
      ProgBar(d, ImVec2(x0, y + st(17)), ImVec2(x1, y + st(25)), p);
      FitText(d, f.ui, st(11), ImVec2(x0, y + st(31)), kit::kInkFaint, TR("Points, flags, medals and stamps raise your rank."), x1 - x0);
      y += st(64);
      kit::Spaced(d, f.typed, st(8.5f), ImVec2(x0, y), kit::kInkSection, TRF("RANK LADDER \xC2\xB7 {} OF {}", rank, career::kTopRank), st(2.4f));
      {  // seven insignia around this one: earned in colour, the next ones faint
        constexpr int kShown = 7;
        const int first = std::clamp(rank - 3, 1, career::kTopRank - kShown + 1);
        const float cell = (x1 - x0) / float(kShown);
        for (int i = 0; i < kShown; ++i) {
          const int r = first + i;
          const bool now = r == rank;
          const ImVec2 cc(x0 + cell * (float(i) + 0.5f), y + st(42));
          if (now) d->AddRect(ImVec2(cc.x - cell * 0.5f, cc.y - st(22)), ImVec2(cc.x + cell * 0.5f, cc.y + st(22)), kit::kStamp, 0, 0, st(2));
          RankArt(d, cc, st(34), cell - st(6), r, r > rank ? IM_COL32(150, 150, 140, 70) : IM_COL32(255, 255, 255, 255));
        }
      }
      y += st(84);
      kit::Spaced(d, f.typed, st(8.5f), ImVec2(x0, y), kit::kInkSection, TR("TIME IN THE FIELD"), st(2.4f));
      kit::AddText(d, f.ui_bold, st(27), ImVec2(x0, y + st(12)), kit::kInk, known ? HoursMinutes(c.Get("seconds")).c_str() : "\xE2\x80\x94");
      std::string sub;
      if (c.Get("rounds")) {
        const char* best = nullptr;
        long long most = 0;
        for (const auto& [key, name] : kCareerMaps)
          if (const long long n = c.Get(std::string("r_map_") + key); n > most) most = n, best = name;
        sub = TRF("{} rounds", Thousands(c.Get("rounds"))) + (best ? " \xC2\xB7 " + TRF("favourite map {}", MapShown(best)) : "");
      } else {
        sub = TR("Your next match starts your record.");
      }
      FitText(d, f.ui, st(11), ImVec2(x0, y + st(50)), kit::kInkFaint, sub, x1 - x0);
      // Joined old records, or the place on the board.
      std::string foot;
      if (!career_set_)
        for (const auto& cl : c.claims)
          if (cl.state != "refused")
            foot += (foot.empty() ? "" : "\n") + (cl.state == "active" ? TRF("With your {} stats: {}", PlatformName(cl.platform), cl.name)
                                                                       : TRF("Your {} stats are being checked: {}", PlatformName(cl.platform), cl.name));
      if (foot.empty())
        if (const auto pl = c.places.find("score"); pl != c.places.end() && c.Get("score"))
          foot = TRF("Place {} of {} by score", Thousands(pl->second.first), Thousands(pl->second.second));
      if (!foot.empty()) kit::Wrapped(d, f.ui, st(11), ImVec2(x0, y + st(66)), kit::kStamp, foot, x1 - x0);
    }

    // ---- the eight numbers, kills by kit and by vehicle, results by map
    {
      const ImVec2 a = st.P(377, 159), b = st.P(924, 640);
      kit::PaperArt(d, a, b);
      const long long kills = c.Get("kills"), deaths = c.Get("deaths"), rounds = c.Get("rounds"), wins = c.Get("wins"), bots = c.Get("botkills");
      const char* dash = "\xE2\x80\x94";
      struct Tile {
        std::string label, big, unit, sub;
      };
      const double minutes = std::max(1.0, double(c.Get("seconds")) / 60.0);
      const auto num = [&](long long n) { return known ? Thousands(n) : std::string(dash); };
      const Tile tiles[8] = {
          {TR("PLAYERS KILLED"), num(kills), "", c.Get("streak") ? TRF("Best streak {}", c.Get("streak")) : TR("Players only")},
          {TR("DEATHS"), num(deaths), "", rounds ? TRF("{:.1f} a round", double(deaths) / double(rounds)) : TR("By players")},
          {TR("K / D"), known ? KdText(kills, deaths) : dash, "", TR("Kills for each death")},
          {TR("SCORE"), num(c.Get("score")), "", TRF("{:.0f} a minute", double(c.Get("score")) / minutes)},
          {TR("FLAGS CAPTURED"), num(c.Get("captures")), "", TRF("{} defended", Thousands(c.Get("defends")))},
          {TR("ROUNDS WON"), num(wins), rounds ? "/ " + Thousands(rounds) : "",
           rounds ? TRF("{} % won", std::llround(100.0 * double(wins) / double(rounds))) : std::string("")},
          {TR("HEADSHOTS"), num(c.Get("headshots")), "",
           kills + bots ? TRF("{} % of kills", std::llround(100.0 * double(c.Get("headshots")) / double(kills + bots))) : TR("Players and bots")},
          {TR("BOTS KILLED"), num(bots), "", TR("Count for rank and medals")}};
      const float tw = (b.x - a.x) / 4, th = st(88);
      for (int i = 0; i < 8; ++i) {
        const ImVec2 t0(a.x + tw * float(i % 4), a.y + th * float(i / 4));
        if (i % 4) d->AddRectFilled(ImVec2(t0.x, t0.y), ImVec2(t0.x + 1, t0.y + th), kit::kRule);
        if (i < 4) d->AddRectFilled(ImVec2(t0.x, t0.y + th - 1), ImVec2(t0.x + tw, t0.y + th), kit::kRule);
        const float room = tw - st(22);
        kit::Spaced(d, f.typed, NpFit(f.typed, st(8), tiles[i].label, room, st(1.6f)), ImVec2(t0.x + st(14), t0.y + st(13)), kit::kInkSection, tiles[i].label, st(1.6f));
        const float uw = tiles[i].unit.empty() ? 0 : kit::TextWidth(f.ui_bold, st(15), tiles[i].unit) + st(4);
        const float bs = NpFit(f.ui_bold, st(31), tiles[i].big, room - uw);
        kit::AddText(d, f.ui_bold, bs, ImVec2(t0.x + st(14), t0.y + st(22) + (st(31) - bs) * 1.1f), kit::kInk, tiles[i].big.c_str());
        if (uw) kit::AddText(d, f.ui_bold, st(15), ImVec2(t0.x + st(18) + kit::TextWidth(f.ui_bold, bs, tiles[i].big), t0.y + st(37)), kit::kInkSection, tiles[i].unit.c_str());
        FitText(d, f.ui, st(10.5f), ImVec2(t0.x + st(14), t0.y + st(64)), kit::kInkFaint, tiles[i].sub, room);
      }
      d->AddRectFilled(ImVec2(a.x, a.y + th * 2 - st(1)), ImVec2(b.x, a.y + th * 2 + st(1)), kit::kInk);
      // Kills as each kit and in each vehicle: a bar each (of the most), with the time where it is counted.
      const float cy = a.y + th * 2 + st(16), cw = (b.x - a.x - st(17) * 2 - st(22)) / 2;
      struct Bar {
        const char* art;
        const char* name;
        long long kills, secs;
      };
      const Bar kits[] = {{"class_infantry", N_("Infantry"), c.Get("as_infantry"), c.Get("r_kit_infantry")},
                          {"class_rifleman", N_("Rifleman"), c.Get("as_rifleman"), c.Get("r_kit_rifleman")},
                          {"class_scout", N_("Scout"), c.Get("as_scout"), c.Get("r_kit_scout")}};
      const Bar vehicles[] = {{"icon_plane", N_("Fighter"), c.Get("plane_kills"), c.Get("plane_time")},
                              {"icon_tank", N_("Tank"), c.Get("tank_kills"), c.Get("tank_time")},
                              {"icon_jeep", N_("Jeep"), c.Get("jeep_kills"), c.Get("jeep_time")},
                              {"icon_boat", N_("Boat"), c.Get("boat_kills"), c.Get("boat_time")}};
      auto bars = [&](float x, const char* title, const Bar* list, int count, float icon_h) {
        PaperLabel(d, st, ImVec2(x, cy), cw, title);
        long long most = 1;
        for (int i = 0; i < count; ++i) most = std::max(most, list[i].kills);
        float y = cy + st(22);
        for (int i = 0; i < count; ++i) {
          const Bar& r = list[i];
          const float iw = kit::ArtAt(d, r.art, ImVec2(0, 0), icon_h, 0, false), ih = icon_h * (iw > st(26) ? st(26) / iw : 1.0f);
          kit::ArtAt(d, r.art, ImVec2(x + st(2), y + st(18) + (icon_h - ih) * 0.5f), ih, IM_COL32(34, 36, 27, 255));
          kit::AddText(d, f.ui_bold, st(13), ImVec2(x + st(38), y + st(4)), kit::kInk, TR(r.name));
          const float nw = kit::TextWidth(f.ui_bold, st(13), TR(r.name));
          const std::string v = !known ? dash : r.secs ? TRF("{} KILLS \xC2\xB7 {}", Thousands(r.kills), Upper(HoursMinutes(r.secs))) : TRF("{} KILLS", Thousands(r.kills));
          const float vs = NpFit(f.typed, st(7.5f), v, cw - st(46) - nw, st(1));
          kit::Spaced(d, f.typed, vs, ImVec2(x + cw - kit::SpacedWidth(f.typed, vs, v, st(1)), y + st(8)), kit::kInkFaint, v, st(1));
          ProgBar(d, ImVec2(x + st(38), y + st(24)), ImVec2(x + cw, y + st(29)), float(double(r.kills) / double(most)));
          d->AddRectFilled(ImVec2(x, y + st(36)), ImVec2(x + cw, y + st(37)), kit::kRule);
          y += st(37);
        }
      };
      bars(a.x + st(17), TR("KILLS BY KIT"), kits, 3, st(20));
      bars(a.x + st(17) + cw + st(22), TR("KILLS BY VEHICLE"), vehicles, 4, st(9));
      // By map: its picture, the rounds won and the K/D there.
      const float my = a.y + st(377), mw = (b.x - a.x - st(34) - st(30)) / 4;
      PaperLabel(d, st, ImVec2(a.x + st(17), my), b.x - a.x - st(34), TR("BY MAP"));
      for (int i = 0; i < 4; ++i) {
        const float x = a.x + st(17) + float(i) * (mw + st(10));
        const std::string k = std::string("r_") + kCareerMaps[i].first + "_";
        const long long won = c.Get(k + "wins"), played = won + c.Get(k + "losses");
        MapPicture(d, st.u * 0.6f, ImVec2(x, my + st(24)), ImVec2(x + mw, my + st(64)), kCareerMaps[i].second);
        kit::AddText(d, f.ui_bold, st(12), ImVec2(x, my + st(68)), kit::kInk, MapShown(kCareerMaps[i].second).c_str());
        const std::string line = !played ? std::string(TR("No rounds yet"))
                                         : TRF("{} of {} won \xC2\xB7 K/D {}", won, played, KdText(c.Get(k + "kills"), c.Get(k + "deaths")));
        FitText(d, f.ui, st(9.5f), ImVec2(x, my + st(84)), kit::kInkFaint, line, mw);
      }
    }

    // ---- medals: the rank, the latest, the totals, the postcards nearest
    {
      const ImVec2 a = st.P(940, 159), b = st.P(1232, 640);
      kit::PaperArt(d, a, b);
      if (ImGui::IsMouseHoveringRect(a, b) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) in.y = true;
      const float x0 = a.x + st(16), w = b.x - a.x - st(32);
      float y = a.y + st(16);
      PaperLabel(d, st, ImVec2(x0, y), w, TR("LATEST MEDALS"));
      y += st(24);
      std::vector<const career::Award*> got;
      int cards = 0;
      long long stamps = 0;
      for (const career::Award& aw : career::Awards()) {
        const int n = career::Times(aw, c.v);
        if (!n) continue;
        got.push_back(&aw);
        if (aw.Stamp()) stamps += n;
        else ++cards;
      }
      std::stable_sort(got.begin(), got.end(), [&](const career::Award* p, const career::Award* q) { return career::LastTime(*p, c.v) > career::LastTime(*q, c.v); });
      const float pw = st(78), ph = st(39), tx = x0 + pw + st(10), tw = w - pw - st(10);
      for (size_t i = 0; i < got.size() && i < 4; ++i, y += st(49)) {
        AwardPicture(d, st, ImVec2(x0, y), ImVec2(x0 + pw, y + ph), *got[i], true);
        FitText(d, f.ui_bold, st(12.5f), ImVec2(tx, y + st(2)), kit::kInk, career::AwardName(*got[i]), tw);
        const int n = career::Times(*got[i], c.v);
        const std::string when = DayText(career::LastTime(*got[i], c.v));
        FitText(d, f.ui, st(10.5f), ImVec2(tx, y + st(20)), kit::kInkFaint, n > 1 ? TRF("{} times \xC2\xB7 {}", n, when) : when, tw);
      }
      if (got.empty()) {
        kit::Wrapped(d, f.ui, st(12), ImVec2(x0, y), kit::kInkFaint, TR("No medals yet. Stamps come from doing one thing well in a round, postcards from doing it all along."), w);
        y += st(62);
      }
      y += st(4);
      PaperLabel(d, st, ImVec2(x0, y), w, TR("COLLECTED"));
      y += st(22);
      // (Dog tags are Reborn's: the original has them, but nobody was ever given one, so Classic has none. docs/STATS.md)
      const std::pair<std::string, std::string> got_of[] = {{TRF("{} of {}", cards, 24), TR("postcards")},
                                                            {Thousands(stamps), TR("stamps")},
                                                            {Thousands(c.Get("tags")), TR("dog tags")}};
      const int kinds = career_set_ ? 3 : 2;
      for (int i = 0; i < kinds; ++i) {
        const float x = x0 + w / float(kinds) * float(i), room = w / float(kinds) - st(6);
        FitText(d, f.ui_bold, st(20), ImVec2(x, y), kit::kInk, known ? got_of[i].first : "\xE2\x80\x94", room);
        FitText(d, f.ui, st(11), ImVec2(x, y + st(27)), kit::kInkFaint, got_of[i].second, room);
      }
      y += st(54);
      PaperLabel(d, st, ImVec2(x0, y), w, TR("NEXT UP"));
      y += st(24);
      NextMedals(d, st, c, ImVec2(x0, y), w, b.y - st(6), 3);
    }
    if (in.accept && old && !career_set_) return OpenOldStats(false);
    if (in.start && protect) return BeginAccount(false);
    if (in.y) {
      page_ = Page::kMedals;
      return;
    }
    if (in.prev_tab) {
      page_ = Page::kAchievements, ach_scroll_ = 0, ach_from_pause_ = false;
      return;
    }
    if (in.next_tab) {
      page_ = Page::kLeaderboards, lb_from_pause_ = false, lb_asked_at_ = -100;
      return;
    }
    if (in.back) BackToMenu(kRowStats, 4);  // back on the menu's Stats & Awards row
  }
  // The postcards nearest to being earned, a picture and a bar each, down to `bottom`.
  void NextMedals(ImDrawList* d, const Stage& st, const ProgCard& c, ImVec2 at, float w, float bottom, size_t most) {
    const kit::Fonts& f = kit::GetFonts();
    struct Near {
      const career::Award* a;
      double have, need;
    };
    std::vector<Near> next;
    for (const career::Award& aw : career::Awards()) {
      Near n{&aw, 0, 0};
      if (!aw.Stamp() && !career::Times(aw, c.v) && career::Progress(aw, c.v, n.have, n.need)) next.push_back(n);
    }
    std::stable_sort(next.begin(), next.end(), [](const Near& p, const Near& q) { return p.have / p.need > q.have / q.need; });
    const float pw = st(78), ph = st(39), tx = at.x + pw + st(10), tw = w - pw - st(10);
    float y = at.y;
    for (size_t i = 0; i < next.size() && i < most && y + ph < bottom; ++i, y += st(49)) {
      AwardPicture(d, st, ImVec2(at.x, y), ImVec2(at.x + pw, y + ph), *next[i].a, false);
      FitText(d, f.ui_bold, st(12.5f), ImVec2(tx, y + st(2)), kit::kInk, career::AwardName(*next[i].a), tw);
      ProgBar(d, ImVec2(tx, y + st(23)), ImVec2(at.x + w, y + st(27)), float(next[i].have / next[i].need));
      kit::AddText(d, f.ui, st(9.5f), ImVec2(tx, y + st(28)), kit::kInkFaint, TRF("{} of {}", Thousands((long long)next[i].have), Thousands((long long)next[i].need)).c_str());
    }
  }
  // The pause menu's third page: the medals the game's HUD announced this round, this rank, and what is near. The original
  // kept the same list for its own menu in a match.
  void RoundMedals(ImDrawList* d, const Stage& st, const ServerInfo* sv, ImVec2 a, ImVec2 b) {
    const kit::Fonts& f = kit::GetFonts();
    kit::PaperArt(d, a, b);
    const float bottom = b.y;
    const ProgCard& c = Career().set[sv && sv->counts_classic ? 0 : 1];
    const float x0 = a.x + st(20), split = a.x + (b.x - a.x) * 0.58f, w0 = split - x0 - st(12);
    float y = a.y + st(18);
    PaperLabel(d, st, ImVec2(x0, y), w0, TR("MEDALS THIS ROUND"));
    y += st(26);
    std::vector<std::pair<const career::Award*, int>> got;  // the newest first
    struct Tag {
      int metal;
      std::string who;
      int times;
    };
    std::vector<Tag> tags;  // the newest first
    for (const round_medals::Shown& s : round_medals::List()) {
      if (const int metal = round_medals::DogTag(s)) {
        const auto at = std::find_if(tags.begin(), tags.end(), [&](const Tag& t) { return t.metal == metal && t.who == s.what; });
        const int n = at == tags.end() ? 0 : at->times;
        if (at != tags.end()) tags.erase(at);
        tags.insert(tags.begin(), {metal, s.what, n + 1});
        continue;
      }
      const career::Award* aw = career::AwardFrom(s.what);
      if (!aw) continue;
      const auto at = std::find_if(got.begin(), got.end(), [&](const auto& g) { return g.first == aw; });
      const int n = at == got.end() ? 0 : at->second;
      if (at != got.end()) got.erase(at);
      got.insert(got.begin(), {aw, n + 1});
    }
    if (!tags.empty()) {  // the last six, two rows along the foot: whose tag it is
      const float th = st(74), top = b.y - th - st(34), tw = w0 / 3;
      PaperLabel(d, st, ImVec2(x0, top), w0, TR("DOG TAGS THIS ROUND"));
      for (size_t i = 0; i < tags.size() && i < 6; ++i) {
        const Tag& t = tags[i];
        const float x = x0 + tw * float(i % 3), ty = top + st(24) + st(38) * float(i / 3), ih = st(32), iw = ih * 164 / 256;
        kit::Art(d, fmt::format("dogtag_{}", t.metal).c_str(), ImVec2(x, ty), ImVec2(x + iw, ty + ih), true);
        FitText(d, f.ui_bold, st(11), ImVec2(x + iw + st(6), ty), kit::kInk, t.who + (t.times > 1 ? " \xC3\x97" + std::to_string(t.times) : ""), tw - iw - st(12));
        FitText(d, f.ui, st(9.5f), ImVec2(x + iw + st(6), ty + st(15)), kit::kInkFaint, t.metal == 3 ? TR("Gold") : t.metal == 2 ? TR("Silver") : TR("Bronze"), tw - iw - st(12));
      }
      b.y = top - st(8);
    }
    const float gap = st(10), cw = (w0 - gap * 2) / 3, ch = cw / 2;
    for (size_t i = 0; i < got.size(); ++i) {
      const ImVec2 p(x0 + (cw + gap) * float(i % 3), y + (ch + st(26)) * float(i / 3));
      if (p.y + ch + st(20) > b.y) break;
      AwardPicture(d, st, p, ImVec2(p.x + cw, p.y + ch), *got[i].first, true);
      const std::string times = got[i].second > 1 ? "\xC3\x97" + std::to_string(got[i].second) : std::string();
      const float tw = kit::TextWidth(f.ui_bold, st(11), times);
      FitText(d, f.ui_bold, st(11), ImVec2(p.x, p.y + ch + st(4)), kit::kInk, career::AwardName(*got[i].first), cw - tw - st(4));
      if (!times.empty()) kit::AddText(d, f.ui_bold, st(11), ImVec2(p.x + cw - tw, p.y + ch + st(4)), kit::kStamp, times.c_str());
    }
    if (got.empty())
      kit::Wrapped(d, f.ui, st(13), ImVec2(x0, y), kit::kInkFaint, TR("None yet. Four kills with one weapon is a stamp already: Medals in the main menu shows them all."), w0);
    // The rank, and what is near.
    b.y = bottom;
    const float x1 = split + st(12), w1 = b.x - st(20) - x1;
    d->AddRectFilled(ImVec2(split, a.y + st(18)), ImVec2(split + 1, b.y - st(16)), kit::kRule);
    y = a.y + st(18);
    const double score = double(c.Get("score"));
    const int rank = career::RankOf(score);
    PaperLabel(d, st, ImVec2(x1, y), w1, TR("YOUR RANK"), sv && sv->counts_classic ? "Classic" : "Reborn");
    RankInsignia(d, st, ImVec2(x1 + st(26), y + st(50)), st(50), rank);
    FitText(d, f.ui_bold, st(16), ImVec2(x1 + st(62), y + st(26)), kit::kInk, career::RankName(rank), w1 - st(62));
    long long left = 0;
    const float p = career::ToNext(score, left);
    ProgBar(d, ImVec2(x1 + st(62), y + st(51)), ImVec2(x1 + w1, y + st(57)), p);
    if (rank < career::kTopRank)
      FitText(d, f.ui, st(11), ImVec2(x1 + st(62), y + st(62)), kit::kInkFaint, TRF("{} points to {}", Thousands(left), career::RankName(rank + 1)), w1 - st(62));
    y += st(96);
    PaperLabel(d, st, ImVec2(x1, y), w1, TR("NEXT UP"));
    NextMedals(d, st, c, ImVec2(x1, y + st(26)), w1, b.y - st(12), 6);
  }

  static constexpr std::pair<const char*, const char*> kCareerMaps[] = {
      {"wake", "Wake Island"}, {"iwo", "Iwo Jima"}, {"guadalcanal", "Guadalcanal"}, {"coral", "Coral Sea"}};

  // ======================================================== Medals: the original's postcards and stamps, weapons, vehicles

  int md_tab_ = 0, md_row_ = 0;

  void MedalsPage(ImDrawList* d, ImGuiIO& io, const Input& in_raw) {
    NotePage("medals");
    Input in = in_raw;
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    MenuChrome(d, io, st, OnlineStatus(online_ok), online_ok);
    const MyCareer& m = Career();
    std::vector<Cue> cues = {{kit::Button::kLB, TR("TABS")}, {kit::Button::kX, "CLASSIC / REBORN"}, {kit::Button::kB, TR("BACK")}};
    FitPrompts(d, st, cues, in);
    MenuFoot(d, st);
    SetSwitch(d, st, in);
    const ProgCard& c = m.set[career_set_];
    const int kTabCount = career_set_ ? 4 : 3;  // Reborn has dog tags too
    if (md_tab_ >= kTabCount) md_tab_ = 0, md_row_ = 0;
    if (in.prev_tab) md_tab_ = (md_tab_ + kTabCount - 1) % kTabCount, md_row_ = 0;
    if (in.next_tab) md_tab_ = (md_tab_ + 1) % kTabCount, md_row_ = 0;
    int have[2] = {0, 0};
    long long stamps = 0;
    for (const career::Award& aw : career::Awards())
      if (const int n = career::Times(aw, c.v)) ++have[aw.Stamp()], stamps += aw.Stamp() ? n : 0;
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim,
                m.known() ? TRF("THE ORIGINAL GAME'S MEDALS \xC2\xB7 {} OF 24 POSTCARDS \xC2\xB7 {} STAMPS", have[0], Thousands(stamps))
                : m.answered ? std::string(TR("THE SERVERS ARE NOT REACHABLE RIGHT NOW")) : std::string(TR("ASKING THE SERVERS...")),
                st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, TR("MEDALS"));
    SetNote(d, st, true);
    const std::string tabs[] = {TR("Postcards"), TR("Stamps"), TR("Weapons and vehicles"), TR("Dog tags")};
    if (const int t = FolderTabs(d, st, st.P(48, 170), tabs, kTabCount, md_tab_); t >= 0) md_tab_ = t, md_row_ = 0;
    const ImVec2 a = st.P(48, 204), b = st.P(872, 640), pa = st.P(887, 204), pb = st.P(1232, 640);
    kit::PaperArt(d, a, b);
    kit::PaperArt(d, pa, pb);
    if (md_tab_ == 2) {
      WeaponTables(d, st, c, a, b, pa, pb);
    } else if (md_tab_ == 3) {
      DogTags(d, st, c, m.known(), a, b, pa, pb);
    } else {
      // ---- 24 pictures, six across
      const auto list = career::Awards().subspan(md_tab_ * 24, 24);
      if (in.left) md_row_ = md_row_ % 6 ? md_row_ - 1 : md_row_ + 5;
      if (in.right) md_row_ = md_row_ % 6 < 5 ? md_row_ + 1 : md_row_ - 5;
      if (in.up) md_row_ = (md_row_ + 18) % 24;
      if (in.down) md_row_ = (md_row_ + 6) % 24;
      md_row_ = std::clamp(md_row_, 0, 23);
      const float gx = st(14), cw = (b.x - a.x - gx * 2) / 6, ch = (b.y - a.y - st(16)) / 4;
      for (int i = 0; i < 24; ++i) {
        const career::Award& aw = list[size_t(i)];
        const int n = career::Times(aw, c.v);
        const ImVec2 c0(a.x + gx + cw * float(i % 6), a.y + st(8) + ch * float(i / 6)), c1(c0.x + cw, c0.y + ch);
        const bool sel = i == md_row_, over = ImGui::IsMouseHoveringRect(c0, c1);
        if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) md_row_ = i;
        const ImVec2 m0(c0.x + st(2), c0.y + st(2)), m1(c1.x - st(2), c1.y - st(2));
        if (sel) d->AddRectFilled(m0, m1, kit::kGreen), d->AddRectFilled(m0, ImVec2(m1.x, m0.y + st(3)), kit::kStamp);
        else if (over) d->AddRectFilled(m0, m1, IM_COL32(34, 36, 27, 18));
        const float pw = cw - st(16), ph = pw * 0.5f;
        const ImVec2 p0(c0.x + st(8), c0.y + st(9));
        AwardPicture(d, st, p0, ImVec2(p0.x + pw, p0.y + ph), aw, n > 0);
        const ImU32 ink = sel ? kit::kCream : n ? kit::kInk : kit::kInkSection;
        const float ty = p0.y + ph + st(5);
        FitText(d, f.ui_bold, st(11), ImVec2(p0.x, ty), ink, career::AwardName(aw), pw - (aw.Stamp() && n ? st(30) : 0));
        double got = 0, need = 0;
        if (aw.Stamp() && n) {
          const std::string x = "\xC3\x97" + std::to_string(n);
          kit::AddText(d, f.ui_bold, st(11), ImVec2(p0.x + pw - kit::TextWidth(f.ui_bold, st(11), x), ty), sel ? kit::kCream : kit::kStamp, x.c_str());
        } else if (!n && career::Progress(aw, c.v, got, need)) {
          ProgBar(d, ImVec2(p0.x, ty + st(18)), ImVec2(p0.x + pw, ty + st(21)), float(got / need), sel ? kit::kCream : kit::kGreen, sel ? IM_COL32(255, 255, 255, 60) : IM_COL32(34, 36, 27, 34));
        }
      }
      // ---- the chosen one
      const career::Award& aw = list[size_t(md_row_)];
      const int n = career::Times(aw, c.v);
      const float x0 = pa.x + st(17), w = pb.x - pa.x - st(34);
      float y = pa.y + st(17);
      AwardPicture(d, st, ImVec2(x0, y), ImVec2(x0 + w, y + w * 0.5f), aw, n > 0);
      y += w * 0.5f + st(14);
      kit::Spaced(d, f.typed, st(8.5f), ImVec2(x0, y), kit::kInkSection, aw.Stamp() ? TR("STAMP \xC2\xB7 WITHIN ONE ROUND") : TR("POSTCARD \xC2\xB7 ONCE, FOR GOOD"), st(1.6f));
      y += st(13);
      FitText(d, f.ui_bold, st(23), ImVec2(x0, y), kit::kInk, career::AwardName(aw), w);
      y += st(35);
      std::string text = career::AwardText(aw);
      if (text.empty()) text = TR("What it takes is written in your game files: it shows here once the game is installed.");
      kit::Wrapped(d, f.ui, st(13.5f), ImVec2(x0, y), kit::kInkFaint, text, w);
      y += kit::WrappedHeight(f.ui, st(13.5f), text, w) + st(14);
      d->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + w, y + st(1.5f)), kit::kInk);
      y += st(10);
      const auto row = [&](const std::string& k, const std::string& v) {
        const float vw = kit::TextWidth(f.ui_bold, st(12.5f), v);
        FitText(d, f.ui, st(12.5f), ImVec2(x0, y), kit::kInkFaint, k, w - vw - st(10));
        kit::AddText(d, f.ui_bold, st(12.5f), ImVec2(x0 + w - vw, y), kit::kInk, v.c_str());
        d->AddRectFilled(ImVec2(x0, y + st(23)), ImVec2(x0 + w, y + st(24)), kit::kRule);
        y += st(30);
      };
      const std::string when = DayText(career::LastTime(aw, c.v));
      double got = 0, need = 0;
      if (aw.Stamp()) {
        row(TR("Earned"), n == 1 ? std::string(TR("once")) : TRF("{} times", Thousands(n)));
        row(TR("Points each time"), std::to_string(aw.points));
        if (n && !when.empty()) row(TR("Last time"), when);
      } else if (n) {
        row(TR("Earned"), when.empty() ? std::string(TR("yes")) : when);
      } else if (career::Progress(aw, c.v, got, need)) {
        row(TR("So far"), TRF("{} of {}", Thousands((long long)got), Thousands((long long)need)));
        ProgBar(d, ImVec2(x0, y), ImVec2(x0 + w, y + st(8)), float(got / need));
      } else {
        row(TR("Not yet earned"), "");
      }
    }
    if (in.back) page_ = Page::kStats;
  }

  // Reborn's dog tags: the three metals with how many of each, those of bots, those lost, and how one is taken.
  void DogTags(ImDrawList* d, const Stage& st, const ProgCard& c, bool known, ImVec2 a, ImVec2 b, ImVec2 pa, ImVec2 pb) {
    const kit::Fonts& f = kit::GetFonts();
    const auto num = [&](const char* k) { return known ? Thousands(c.Get(k)) : std::string("\xE2\x80\x94"); };
    const std::tuple<const char*, const char*, std::string> metals[] = {{"r_tag_bronze", TR("Bronze"), TR("Players up to rank 9")},
                                                                        {"r_tag_silver", TR("Silver"), TR("Players of rank 10 to 19")},
                                                                        {"r_tag_gold", TR("Gold"), TR("Players of rank 20 and up")}};
    const float x0 = a.x + st(20), w = b.x - a.x - st(40), cw = w / 3;
    PaperLabel(d, st, ImVec2(x0, a.y + st(16)), w, TR("TAKEN FROM PLAYERS"));
    for (int i = 0; i < 3; ++i) {
      const auto& [key, name, whose] = metals[i];
      const float cx = x0 + cw * (float(i) + 0.5f), ih = st(150), iw = ih * 164 / 256, top = a.y + st(46);
      const bool got = c.Get(key) > 0;
      kit::Art(d, fmt::format("dogtag_{}", i + 1).c_str(), ImVec2(cx - iw * 0.5f, top), ImVec2(cx + iw * 0.5f, top + ih), true, got ? IM_COL32(255, 255, 255, 255) : IM_COL32(120, 118, 108, 110));
      const auto middle = [&](ImFont* font, float size, float y, ImU32 ink, const std::string& t) {
        const float s = NpFit(font, st(size), t, cw - st(10));
        kit::AddText(d, font, s, ImVec2(cx - kit::TextWidth(font, s, t) * 0.5f, y), ink, t.c_str());
      };
      middle(f.ui_bold, 31, top + ih + st(8), got ? kit::kInk : kit::kInkSection, num(key));
      middle(f.ui_bold, 14, top + ih + st(50), kit::kInk, name);
      middle(f.ui, 11.5f, top + ih + st(71), kit::kInkFaint, whose);
    }
    // All of them, those of bots, and one's own in other hands.
    const std::pair<const char*, std::string> rows[] = {{TR("From players, all together"), num("dogt")}, {TR("From bots"), num("bottags")}, {TR("Your own tag, taken by players"), num("dogr")}};
    float y = a.y + st(308);
    d->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + w, y + st(1.5f)), kit::kInk);
    y += st(10);
    for (const auto& [what, n] : rows) {
      const float nw = kit::TextWidth(f.ui_bold, st(14), n);
      FitText(d, f.ui, st(14), ImVec2(x0, y), kit::kInkFaint, what, w - nw - st(10));
      kit::AddText(d, f.ui_bold, st(14), ImVec2(x0 + w - nw, y), kit::kInk, n.c_str());
      d->AddRectFilled(ImVec2(x0, y + st(26)), ImVec2(x0 + w, y + st(27)), kit::kRule);
      y += st(35);
    }
    // How.
    const float px = pa.x + st(17), pw = pb.x - pa.x - st(34);
    y = pa.y + st(17);
    PaperLabel(d, st, ImVec2(px, y), pw, TR("HOW TO TAKE ONE"));
    y += st(28);
    for (const char* t : {TR("Kill an enemy with your knife, bayonet, sword or wrench, and their dog tag is yours."),
                          TR("It is worth 3 points and the rank of the player you took it from. A bot's is bronze and worth 3 points."),
                          TR("The original game had dog tags but never gave one. They are only in Reborn matches: Classic stays as it was.")}) {
      kit::Wrapped(d, f.ui, st(13.5f), ImVec2(px, y), kit::kInkFaint, t, pw);
      y += kit::WrappedHeight(f.ui, st(13.5f), t, pw) + st(14);
    }
  }

  // The folder tabs over a paper from `at` (its top left); a click's tab, else -1.
  int FolderTabs(ImDrawList* d, const Stage& st, ImVec2 at, const std::string* names, int count, int current) {
    const kit::Fonts& f = kit::GetFonts();
    const float h = st(34), size = st(13);
    std::vector<std::pair<ImVec2, ImVec2>> boxes;
    float x = at.x;
    for (int t = 0; t < count; ++t) {
      const float w = st(44) + kit::TextWidth(f.ui_bold, size, names[t]);
      boxes.push_back({ImVec2(x, at.y), ImVec2(x + w, at.y + h)});
      x += w - st(3);
    }
    int clicked = -1;
    auto tab = [&](int t) {
      const bool cur = t == current;
      const ImVec2 a(boxes[size_t(t)].first.x, boxes[size_t(t)].first.y + (cur ? 0 : st(4))), b = boxes[size_t(t)].second;
      const bool over = !cur && ImGui::IsMouseHoveringRect(a, b);
      kit::FolderTab(d, a, b, st.u, cur, over);
      kit::AddText(d, f.ui_bold, size, ImVec2(a.x + st(22), a.y + (b.y - a.y - size * 1.45f) * 0.5f), cur ? kit::kInk : IM_COL32(34, 36, 27, 215), names[t].c_str());
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = t;
    };
    for (int t = count - 1; t >= 0; --t)
      if (t != current) tab(t);
    tab(current);
    return clicked;
  }

  // Every weapon and vehicle, as the game itself keeps them.
  void WeaponTables(ImDrawList* d, const Stage& st, const ProgCard& c, ImVec2 a, ImVec2 b, ImVec2 pa, ImVec2 pb) {
    const kit::Fonts& f = kit::GetFonts();
    struct Gun {
      const char* name;
      std::vector<const char*> of;  // the game's own names
    };
    static const std::vector<Gun> kGuns = {
        {"Thompson", {"Thompson"}}, {"Type 100", {"Nambu100"}}, {"M1 Garand", {"garand"}}, {"Type 5", {"Type5"}},
        {"Springfield", {"Springfield"}}, {"Type 97", {"K98"}}, {"M1911", {"m1911"}}, {"Type 14", {"Nambupistol"}},
        {N_("Hand grenades"), {"HGUS", "HGJAP"}}, {N_("Rifle grenades"), {"USrf", "JAPrf"}}, {N_("Rockets"), {"M18US", "M18JAP"}},
        {N_("Explosives"), {"ExpackUS", "ExpackJAP"}}, {N_("Bayonet"), {"bayonetUS", "bayonetJAP"}},
        {N_("Sword, knife and wrench"), {"Shingunto", "Knife", "Wrenchus", "Wrenchjap"}}, {N_("Run over"), {"road"}}};
    const auto sum = [&](const Gun& g, const char* head, const char* tail) {
      double n = 0;
      for (const char* w : g.of) n += ProgCard::Of(c.v, std::string(head) + w + tail);
      return (long long)(n + 0.5);
    };
    const char* dash = "\xE2\x80\x94";
    const float colr[] = {st(420), st(560), st(690), st(806)};
    const char* heads[] = {TR("KILLS"), TR("HEADSHOTS"), TR("ACCURACY"), TR("TIME")};
    const float rh = (b.y - a.y - st(30)) / float(kGuns.size());
    kit::Spaced(d, f.typed, st(8.5f), ImVec2(a.x + st(17), a.y + st(11)), kit::kInkSection, TR("WEAPONS"), st(2));
    for (int i = 0; i < 4; ++i) kit::Spaced(d, f.typed, st(8.5f), ImVec2(a.x + colr[i] - kit::SpacedWidth(f.typed, st(8.5f), heads[i], st(1.4f)), a.y + st(11)), kit::kInkSection, heads[i], st(1.4f));
    d->AddRectFilled(ImVec2(a.x, a.y + st(28)), ImVec2(b.x, a.y + st(30)), kit::kInk);
    long long most = 1;
    for (const Gun& g : kGuns) most = std::max(most, sum(g, "c_", "__kw_g"));
    for (size_t i = 0; i < kGuns.size(); ++i) {
      const Gun& g = kGuns[i];
      const long long kills = sum(g, "c_", "__kw_g"), shots = sum(g, "c_", "__sfw_g"), hits = sum(g, "c_", "__shw_g"), heads_n = sum(g, "c__", "_hsh_g"), secs = sum(g, "c_", "__sw_g");
      const float y = a.y + st(30) + rh * float(i), ty = y + rh * 0.5f - st(9);
      kit::AddText(d, f.ui_bold, st(13), ImVec2(a.x + st(17), ty), kills || shots ? kit::kInk : kit::kInkSection, i < 8 ? g.name : TR(g.name));
      ProgBar(d, ImVec2(a.x + st(210), y + rh * 0.5f - st(2)), ImVec2(a.x + st(350), y + rh * 0.5f + st(3)), float(double(kills) / double(most)));
      const auto right = [&](int col, const std::string& t) { kit::AddText(d, f.ui_bold, st(13), ImVec2(a.x + colr[col] - kit::TextWidth(f.ui_bold, st(13), t), ty), t == dash ? kit::kInkSection : kit::kInk, t.c_str()); };
      right(0, kills ? Thousands(kills) : dash), right(1, heads_n ? Thousands(heads_n) : dash);
      right(2, shots && hits && i < 8 ? fmt::format("{:.0f} %", std::min(100.0, 100.0 * double(hits) / double(shots))) : dash);
      right(3, secs >= 60 ? HoursMinutes(secs) : dash);
      d->AddRectFilled(ImVec2(a.x, y + rh - 1), ImVec2(b.x, y + rh), kit::kRule);
    }
    static const std::vector<Gun> kRides = {{"F4U Corsair", {"Corsair"}}, {"A6M Zero", {"Zero"}}, {N_("Air raid"), {"bombers"}}, {"M4 Sherman", {"Sherman"}}, {"Type 97 Chi-Ha", {"Chiha"}},
                                            {"Willys MB", {"Willys"}}, {"Type 95 Kurogane", {"Kuregane"}}, {N_("Landing craft"), {"boav"}}, {N_("Anti aircraft gun"), {"aav"}}, {N_("Machine gun"), {"mgstat"}}};
    kit::Spaced(d, f.typed, st(8.5f), ImVec2(pa.x + st(17), pa.y + st(11)), kit::kInkSection, TR("VEHICLES"), st(2));
    const float c1 = pa.x + st(235), c2 = pb.x - st(17), vh = (pb.y - pa.y - st(30)) / float(kRides.size());
    kit::Spaced(d, f.typed, st(8.5f), ImVec2(c1 - kit::SpacedWidth(f.typed, st(8.5f), heads[0], st(1.4f)), pa.y + st(11)), kit::kInkSection, heads[0], st(1.4f));
    kit::Spaced(d, f.typed, st(8.5f), ImVec2(c2 - kit::SpacedWidth(f.typed, st(8.5f), heads[3], st(1.4f)), pa.y + st(11)), kit::kInkSection, heads[3], st(1.4f));
    d->AddRectFilled(ImVec2(pa.x, pa.y + st(28)), ImVec2(pb.x, pa.y + st(30)), kit::kInk);
    for (size_t i = 0; i < kRides.size(); ++i) {
      const Gun& g = kRides[i];
      const long long kills = sum(g, "c__", "_ki_g"), secs = sum(g, "c_", "__si_g");
      const float y = pa.y + st(30) + vh * float(i), ty = y + vh * 0.5f - st(9);
      FitText(d, f.ui_bold, st(13), ImVec2(pa.x + st(17), ty), kills || secs ? kit::kInk : kit::kInkSection, TR(g.name), st(150));
      const std::string k = kills ? Thousands(kills) : dash, t = secs >= 60 ? HoursMinutes(secs) : dash;
      kit::AddText(d, f.ui_bold, st(13), ImVec2(c1 - kit::TextWidth(f.ui_bold, st(13), k), ty), kills ? kit::kInk : kit::kInkSection, k.c_str());
      kit::AddText(d, f.ui_bold, st(13), ImVec2(c2 - kit::TextWidth(f.ui_bold, st(13), t), ty), secs >= 60 ? kit::kInk : kit::kInkSection, t.c_str());
      d->AddRectFilled(ImVec2(pa.x, y + vh - 1), ImVec2(pb.x, y + vh), kit::kRule);
    }
  }

  // ======================================================== Your old stats: a record of the original game joins Classic

  enum OldStep { kOldEdit, kOldLooking, kOldFound, kOldClaiming, kOldDone, kOldReporting, kOldReported };
  enum OldFocus { kOldPlatform, kOldName, kOldGo };
  OldStep old_step_ = kOldEdit;
  int old_focus_ = kOldName, old_platform_ = 0, old_ask_ = 0;  // 0 PlayStation 3, 1 Xbox 360
  bool old_setup_ = false;                                      // the first start's page, after the name
  std::string old_name_, old_said_, old_record_, old_shown_;    // typed; what the page says; the record found; the text at the last frame
  bool old_bad_ = false;

  static const char* OldPlatform(int p) { return p ? "xbox" : "ps3"; }
  void OpenOldStats(bool setup) {
    old_setup_ = setup, old_step_ = kOldEdit, old_said_.clear(), old_record_.clear(), old_name_.clear(), old_shown_.clear();
    old_focus_ = kOldPlatform;
    const MyCareer& m = Career();
    old_platform_ = OldHas(m, 0) && !OldHas(m, 1) ? 1 : 0;
    osk_.open = false;
    page_ = Page::kOldStats;
    REXLOG_INFO("BF old stats: opened{}", setup ? " in the setup" : "");
  }
  static const ProgCard::Claim* OldHas(const MyCareer& m, int platform) {
    for (const auto& c : m.set[0].claims)
      if (c.platform == OldPlatform(platform) && c.state != "refused") return &c;
    return nullptr;
  }
  void OldLeave() {
    osk_.open = false;
    if (old_setup_) {
      page_ = Page::kName, setup_skip_ask_ = true, popup_row_ = 0;  // on to the setup's question (NpFinish)
      settle_until_ = ImGui::GetTime() + 0.25;
    } else {
      page_ = Page::kStats, career_set_ = 0;
    }
  }
  // One signed request; its reply is read by OldTick.
  void OldAsk(const char* op, const std::string& fields, OldStep step) {
    const std::string code = CareerCodeFor(settings_.Get("player_name", ""));
    if (code.empty() || prog_old_.busy.load()) return;
    old_step_ = step, old_said_.clear(), old_bad_ = false;
    prog_old_.asked_at = -100;
    REXLOG_INFO("BF old stats: {} asked ({})", op, OldPlatform(old_platform_));  // never the name
    ProgRun(prog_old_, std::string(op) + std::to_string(++old_ask_), [code, o = std::string(op), fields, to = CareerBackend()](std::string& reply) {
      return SignedRegistryRequest(code, o, fields, reply, to) && reply.find("\"" + o + "\"") != std::string::npos;
    }, 0);
  }
  std::string OldFields() const { return std::string(OldPlatform(old_platform_)) + "|" + (old_record_.empty() ? old_name_ : JsonField(old_record_, "name")); }
  void OldTick() {
    if (old_step_ != kOldLooking && old_step_ != kOldClaiming && old_step_ != kOldReporting) return;
    std::string reply;
    bool ok;
    {
      std::lock_guard lock(prog_old_.mutex);
      if (!prog_old_.answered) return;
      reply = prog_old_.reply, ok = prog_old_.ok;
    }
    const std::string why = JsonField(reply, "why");
    const auto back = [&](OldStep step, const std::string& said) { old_step_ = step, old_said_ = said, old_bad_ = true; };
    if (!ok) return back(old_step_ == kOldLooking ? kOldEdit : kOldFound, TR("No answer from the Reborn servers. Nothing is lost: try again in a moment."));
    if (old_step_ == kOldLooking) {
      if (JsonField(reply, "found") != "true") {
        REXLOG_INFO("BF old stats: nothing found ({})", why);
        return back(kOldEdit, why == "too_many" ? TR("Too many names were looked up from your connection this hour. Try again later.")
                              : why == "off"    ? TR("The old records are not available right now. Try again later.")
                                                : TRF("No {} record has that name. Check the spelling: it is the name you had then.", PlatformName(OldPlatform(old_platform_))));
      }
      old_record_ = reply, old_step_ = kOldFound, old_focus_ = kOldGo;
      REXLOG_INFO("BF old stats: a record found{}", JsonField(reply, "taken") == "true" ? ", taken" : "");
    } else if (old_step_ == kOldClaiming) {
      if (JsonField(reply, "ok") != "true") {
        REXLOG_INFO("BF old stats: the claim was refused ({})", why);
        if (why == "taken") old_record_.insert(old_record_.size() - 1, ", \"taken\": true");
        return back(kOldFound, why == "taken"       ? TR("Somebody else added this record a moment ago.")
                               : why == "have_one"  ? TR("You have a record from there already: one for each console.")
                               : why == "protect_first" ? TR("Protect your name first: old stats join a protected name.")
                                                        : TR("The online service did not take it. Try again in a moment."));
      }
      old_step_ = kOldDone, old_bad_ = false;
      old_said_ = why == "review" ? TR("Thank you. This is one of the highest records of all, so a person checks it first. It joins your Classic stats after that.")
                                  : TR("Welcome back! Your old stats are part of your Classic stats now: rank, medals and all.");
      REXLOG_INFO("BF old stats: claimed{}", why == "review" ? ", waiting for a person" : "");
      prog_me_.asked_at = -100;
    } else {
      old_step_ = kOldReported, old_bad_ = JsonField(reply, "ok") != "true";
      old_said_ = old_bad_ ? TR("This record was reported from here before. A person looks at it.")
                           : TR("Thank you. The record is on hold until a person has looked at it. Ask on our Discord if you can show that it is yours.");
    }
  }
  static bool OldChar(ImWchar c) { return c < 128 && (std::isalnum(int(c)) || c == ' ' || c == '-' || c == '_'); }

  void OldStatsPage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage("old stats");
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    OldTick();
    const MyCareer& m = Career(old_step_ == kOldDone ? 5 : 15);
    if (old_setup_) {
      Chrome(d, io, st, 2, SceneBehind() ? 0.82f : 0);
      if (!Settled()) in = {};
    } else {
      MenuBackdrop(d, io.DisplaySize, st);
      bool online_ok = false;
      MenuChrome(d, io, st, OnlineStatus(online_ok), online_ok);
    }
    Input keys_in;
    if (osk_.open) keys_in = in, in = {};
    const bool wait = old_step_ == kOldLooking || old_step_ == kOldClaiming || old_step_ == kOldReporting;
    const bool done = old_step_ == kOldDone || old_step_ == kOldReported;
    const bool taken = old_step_ == kOldFound && JsonField(old_record_, "taken") == "true";
    const bool protect_first = !NameProtected();
    const ProgCard::Claim* mine = OldHas(m, old_platform_);
    // ---- typing: a keyboard's letters go into the name at once
    if (!wait && !done && !protect_first && !mine) {
      ImGuiContext& g = *ImGui::GetCurrentContext();
      g.PlatformImeData.WantTextInput = true;
      g.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID;
      if (!osk_.open) {
        for (int i = 0; i < io.InputQueueCharacters.Size; ++i)
          if (OldChar(io.InputQueueCharacters[i]) && old_name_.size() < 16) old_name_ += char(io.InputQueueCharacters[i]), old_focus_ = kOldName;
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !old_name_.empty()) old_name_.pop_back(), old_focus_ = kOldName;
        if (paste::Pressed())
          for (char ch : paste::Text())
            if (OldChar(ImWchar(static_cast<unsigned char>(ch))) && old_name_.size() < 16) old_name_ += ch;
      }
    }
    if (old_name_ != old_shown_ && old_step_ == kOldFound) old_step_ = kOldEdit, old_record_.clear(), old_said_.clear();
    old_shown_ = old_name_;
    // ---- what the green button does now
    const std::string go = done                       ? (old_setup_ ? TR("CONTINUE") : TR("SEE MY CLASSIC STATS"))
                           : protect_first            ? TR("PROTECT YOUR NAME")
                           : mine                     ? (old_setup_ ? TR("CONTINUE") : TR("BACK"))
                           : taken                    ? TR("REPORT: THIS IS MY RECORD")
                           : old_step_ == kOldFound   ? TR("ADD TO MY CLASSIC STATS")
                           : old_step_ == kOldLooking ? TR("LOOKING...")
                           : wait                     ? TR("ONE MOMENT...")
                                                      : TR("FIND MY STATS");
    const bool can = !wait && (done || protect_first || mine || old_step_ == kOldFound || old_name_.size() >= 2);
    // ---- the prompts
    std::vector<Cue> cues;
    if (osk_.open) cues = OskCues();
    else {
      if (!mine && !done && !protect_first) cues.push_back({kit::Button::kX, TR("TYPE THE NAME"), "A-Z"});
      cues.push_back({kit::Button::kA, go, "Enter"});
      cues.push_back({kit::Button::kB, old_setup_ && !done ? TR("SKIP") : TR("BACK")});
    }
    Input typed;
    FitPrompts(d, st, cues, osk_.open ? typed : in);
    if (typed.accept || typed.x || typed.y || typed.start || typed.back) keys_in = typed;
    if (!old_setup_) MenuFoot(d, st);
    kit::Spaced(d, f.typed, st(10.5f), st.P(48, 91), kit::kKhakiDim, TR("THE ORIGINAL BATTLEFIELD 1943 \xC2\xB7 PLAYSTATION 3 AND XBOX 360"), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(40), st.P(48, 105), kit::kCream, TR("YOUR OLD STATS"));
    if (!old_setup_) PlaytestLine(d, st);

    // ---- the form
    const ImVec2 a = st.P(48, 159), b = st.P(796, 640);
    kit::PaperArt(d, a, b);
    const float x0 = a.x + st(28), w = b.x - a.x - st(56);
    float y = a.y + st(22);
    const bool pad = device_ == Device::kPad;
    PaperLabel(d, st, ImVec2(x0, y), w, TR("1. Where did you play?"));
    y += st(28);
    for (int p = 0; p < 2; ++p) {
      const ImVec2 q0(x0 + (w + st(14)) * 0.5f * float(p), y), q1(q0.x + (w - st(14)) * 0.5f, y + st(46));
      const bool on = p == old_platform_, over = ImGui::IsMouseHoveringRect(q0, q1);
      d->AddRectFilled(q0, q1, on ? kit::kGreen : over ? kit::kPaperLight : kit::kPaperDim);
      d->AddRect(q0, q1, pad && old_focus_ == kOldPlatform && on ? kit::kStamp : kit::kBorder, 0, 0, st(pad && old_focus_ == kOldPlatform && on ? 3 : 1));
      const std::string t = PlatformName(OldPlatform(p));
      kit::AddText(d, f.ui_bold, st(17), ImVec2(q0.x + st(16), (q0.y + q1.y) * 0.5f - st(12)), on ? kit::kCream : kit::kInk, t.c_str());
      if (OldHas(m, p)) NpMark(d, ImVec2(q1.x - st(36), (q0.y + q1.y) * 0.5f), st(20), true);
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !wait) OldPick(p);
    }
    y += st(64);
    PaperLabel(d, st, ImVec2(x0, y), w, TR("2. Your name there"));
    y += st(28);
    if (mine) {
      kit::AddText(d, f.ui_bold, st(20), ImVec2(x0, y), kit::kInk, mine->name.c_str());
      const std::string t = mine->state == "active" ? TR("Part of your Classic stats.")
                            : mine->state == "review" ? TR("One of the highest records of all: a person checks it first, then it joins your Classic stats.")
                                                      : TR("Somebody else says this record is theirs. It is on hold until a person has looked at it.");
      kit::Wrapped(d, f.ui, st(13.5f), ImVec2(x0, y + st(30)), kit::kInkFaint, t, w);
    } else {
      const ImVec2 n0(x0, y), n1(x0 + w, y + st(48));
      if (NpBox(d, st, n0, n1, old_name_, !done && !wait && (old_focus_ == kOldName || !pad), pad && old_focus_ == kOldName, std::to_string(old_name_.size()) + " / 16") && !done && !wait) {
        old_focus_ = kOldName;
        if (pad) OpenKeys();
      }
    }
    y += st(66);
    if (old_step_ == kOldFound || old_step_ == kOldClaiming || old_step_ == kOldReporting || done) {
      // ---- the record found
      const std::string& r = old_record_;
      const ImVec2 r0(x0, y), r1(x0 + w, y + st(112));
      d->AddRectFilled(r0, r1, kit::kPaperLight);
      d->AddRect(r0, r1, kit::kBorder, 0, 0, 1.0f);
      const int rank = std::clamp(int(JsonNumber(r, "rank")), 0, career::kTopRank);
      RankInsignia(d, st, ImVec2(r0.x + st(58), (r0.y + r1.y) * 0.5f), st(76), rank);
      const float tx = r0.x + st(118), tw = r1.x - tx - st(14);
      FitText(d, f.ui_bold, st(21), ImVec2(tx, r0.y + st(9)), kit::kInk, JsonField(r, "name"), tw);
      FitText(d, f.ui, st(12), ImVec2(tx, r0.y + st(37)), kit::kInkFaint, TRF("{} \xC2\xB7 rank {} \xC2\xB7 {}", career::RankName(rank), rank, PlatformName(OldPlatform(old_platform_))), tw);
      const std::pair<const char*, std::string> cols[] = {{TR("SCORE"), Thousands(JsonNumber(r, "score"))}, {TR("KILLS"), Thousands(JsonNumber(r, "kills"))},
                                                          {TR("K / D"), KdText(JsonNumber(r, "kills"), JsonNumber(r, "deaths"))}, {TR("TIME"), HoursMinutes(JsonNumber(r, "seconds"))}};
      for (int i = 0; i < 4; ++i) {
        const float x = tx + tw * 0.25f * float(i);
        kit::Spaced(d, f.typed, st(8), ImVec2(x, r0.y + st(63)), kit::kInkSection, cols[i].first, st(1.6f));
        FitText(d, f.ui_bold, st(19), ImVec2(x, r0.y + st(74)), kit::kInk, cols[i].second, tw * 0.25f - st(8));
      }
      y = r1.y + st(12);
    }
    {  // ---- what there is to say, and the button at the foot
      std::string t = old_said_;
      if (t.empty() && protect_first) t = TR("Old stats join a protected name, so nobody else can take them. Protecting is free and needs no email and no password.");
      if (t.empty() && taken) t = TR("Somebody has added this record already. If it is yours, report it: it is put on hold and a person looks at it.");
      if (t.empty() && old_step_ == kOldFound) t = TR("Is this you? Add only your own record: one that turns out to be somebody else's is taken back.");
      if (!t.empty()) {
        float size = st(14);
        while (size > st(9) && y + kit::WrappedHeight(f.ui, size, t, w) > b.y - st(66)) size -= st(0.5f);
        kit::Wrapped(d, f.ui, size, ImVec2(x0, y), old_bad_ ? kit::kRed : done ? kit::kGreen : kit::kInk, t, w);
      }
      const NpBtn btn = NpButton(d, st, ImVec2(x0, b.y - st(62)), st(42), kit::Button::kA, {"Enter"}, go, taken ? 1 : 0, can, pad && old_focus_ == kOldGo);
      if (btn.clicked) in.accept = true, old_focus_ = kOldGo;
    }
    // ---- how it works, at the right
    {
      const ImVec2 p0 = st.P(812, 159), p1 = st.P(1232, 640);
      kit::Rail(d, p0, p1, st.u, IM_COL32(24, 25, 20, 235));
      const float px = p0.x + st(24), pw = p1.x - p0.x - st(48);
      float py = p0.y + st(22);
      kit::Heading(d, st(28), ImVec2(px, py), kit::kCream, TR("HOW IT WORKS"), st(1), pw);
      py += st(44);
      const std::pair<const char*, const char*> points[] = {
          {N_("Your years on console"), N_("The ranks, medals and kills of more than two and a half million players of the original were kept by the archive at battlefield.rip. Yours may be there.")},
          {N_("They join Classic"), N_("Old stats become part of your Classic stats. Your Reborn stats stay what you earn here.")},
          {N_("First come, first served"), N_("Each record can be added once: one from PlayStation 3 and one from Xbox 360 for each protected name.")},
          {N_("Fair for everyone"), N_("The very highest records are checked by a person first. If somebody added yours, report it here.")}};
      float size = 14;
      const auto total = [&](float s) {
        float h = 0;
        for (const auto& [t, x] : points) h += st(s * 1.5f) + kit::WrappedHeight(f.ui, st(s), TR(x), pw) + st(16);
        return h;
      };
      while (size > 9 && py + total(size) > p1.y - st(8)) size -= 0.5f;
      for (const auto& [t, x] : points) {
        FitText(d, f.ui_bold, st(size + 1.5f), ImVec2(px, py), kit::kCream, TR(t), pw);
        py += st(size * 1.5f) + st(2);
        kit::Wrapped(d, f.ui, st(size), ImVec2(px, py), kit::kKhaki, TR(x), pw);
        py += kit::WrappedHeight(f.ui, st(size), TR(x), pw) + st(14);
      }
    }
    // ---- the on screen keyboard over it
    if (osk_.open) {
      std::string text = old_name_;
      if (OskDraw(d, io, st, keys_in, text, 16, TR("Your name there"))) old_focus_ = kOldGo;
      old_name_.clear();
      for (char ch : text)
        if (OldChar(ImWchar(static_cast<unsigned char>(ch)))) old_name_ += ch;
      return;
    }
    // ---- the actions
    if (in.up && old_focus_ > kOldPlatform) --old_focus_;
    if (in.down && old_focus_ < kOldGo) ++old_focus_;
    if ((in.left || in.right) && (old_focus_ == kOldPlatform || mine) && !wait) OldPick(1 - old_platform_);
    if (in.back) return OldLeave();
    if (in.x && !mine && !done && !wait && !protect_first) return OpenKeys();
    if (!in.accept) return;
    // A controller's A on the console or the name goes on to the next step; Enter does what the green button says.
    if (!accept_from_key_ && pad && !done && !protect_first && !mine) {
      if (old_focus_ == kOldPlatform) return void(old_focus_ = kOldName);
      if (old_focus_ == kOldName) return OpenKeys();
    }
    if (!can) return;
    if (done || mine) return OldLeave();
    if (protect_first) return BeginAccount(false);
    if (taken) return OldAsk("career_report", OldFields() + "|from the game: this record is mine", kOldReporting);
    if (old_step_ == kOldFound) return OldAsk("career_claim", OldFields(), kOldClaiming);
    OldAsk("career_look", OldFields(), kOldLooking);
  }
  void OldPick(int platform) {
    if (platform == old_platform_ && old_step_ == kOldEdit) return;
    old_platform_ = platform, old_step_ = kOldEdit, old_record_.clear(), old_said_.clear(), old_bad_ = false;
  }
