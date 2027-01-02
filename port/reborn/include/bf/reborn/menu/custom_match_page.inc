  // Custom Match as one page (docs/r2d/match-pages.md): the kinds of match that the dedicated servers have as cards at the
  // top, every setting in one list under them, what the chosen one does at the right, and the two ways to host below that.
  // A part of Reborn's menu class, after graphics_page.inc. What a match is made of stays in Reborn's own fields (pm_*,
  // game_menu_launcher.inc), and HostPrivateMatch starts it. BF_FEATURES_CUSTOM_MATCH_PAGE=0: Reborn's page.
  static bool CustomPageOn() {
    static const bool on = [] { const char* v = std::getenv("BF_FEATURES_CUSTOM_MATCH_PAGE"); return !v || *v != '0'; }();
    return on;
  }

  // ---- the kinds of match (Offline with Bots has them too)
  enum MatchKind { kKindClassic, kKindReborn, kKindFlag, kKindAir, kKindLarge, kKindChristmas, kKindRush };  // saved as numbers: new ones at the end
  static constexpr int kPresets = 6;  // of Custom Match: those that a dedicated server can be, but for the event
  // Custom Match's cards in their order, the event's left out. Rush, the newest, is the last of them.
  static int CardKind(int card) { return card == kPresets - 1 ? int(kKindRush) : card; }
  static int KindCard(int kind) { return kind == kKindRush ? kPresets - 1 : kind; }
  struct KindOf {
    const char *name, *line, *about, *picture;
    float middle;  // of the picture, where to look
  };
  static const KindOf& Kind(int kind) {
    static constexpr KindOf kKinds[] = {
        {N_("CLASSIC"), N_("Conquest, as in 2009"),
         N_("The original game by day. Take the flags and hold them until the other team has no tickets left."), "squad", 0.62f},
        {N_("REBORN OPERATIONS"), N_("Conquest by night and at dawn"),
         N_("Night Ops and Daybreak rounds with the new graphics. A storm builds up while the tickets run out."), "kinds/reborn", 0.44f},
        {N_("CAPTURE THE FLAG"), N_("Their flag, your base"),
         N_("Take the other team's flag and bring it home while your own is still there. Three captures win the round."), "kinds/flag", 0.24f},
        {N_("AIR SUPERIORITY"), N_("Planes over all four islands"),
         N_("Everybody flies. Shoot down the other team over the islands and hold the sky between them."), "kinds/air", 0.42f},
        {N_("LARGE CONQUEST"), N_("Two huge maps"),
         N_("Wake Island, Guadalcanal, Iwo Jima and the small islands between them on one huge map, or the whole Isle of Arran. For 64 players, with twice the tickets of a normal match."),
         "kinds/large", 0.5f},
        {N_("CHRISTMAS EVENT"), N_("Four modes in the snow"),
         N_("A boss fight on frozen Wake Island, Santa's Air Raid, the Present Run and Capture the Flag. Open all year."), "kinds/christmas", 0.5f},
        {N_("RUSH"), N_("Attack and defend"),
         N_("Attackers blow up both M-COM Stations of a base, and the next base opens. Defenders hold them until the attackers run out of tickets. You play each map twice, once on each side."),
         "kinds/rush", 0.37f}};
    return kKinds[std::clamp(kind, 0, int(std::size(kKinds)) - 1)];
  }
  // One of our pictures over a..b, cut and not stretched. `middle`: the part of its width that is wanted in the middle.
  static void KindPicture(ImDrawList* d, ImVec2 a, ImVec2 b, const std::string& name, float middle, ImU32 tint = IM_COL32_WHITE) {
    const float w = std::max(b.x - a.x, (b.y - a.y) * 16 / 9), h = w * 9 / 16;
    const float x = std::clamp((a.x + b.x) * 0.5f - w * middle, b.x - w, a.x), y = (a.y + b.y - h) * 0.5f;
    d->PushClipRect(a, b, true);
    if (!kit::DrawImageFile(d, ExecutableDir() / "data" / "loading" / (name + ".jpg"), ImVec2(x, y), ImVec2(x + w, y + h), false, false, 1280, tint))
      d->AddRectFilled(a, b, IM_COL32(40, 46, 42, 255));
    d->PopClipRect();
  }
  static void KindShade(ImDrawList* d, ImVec2 a, ImVec2 b, float from, int most) {  // darker toward the foot, for words on it
    const ImU32 none = IM_COL32(10, 11, 7, 0), dark = IM_COL32(10, 11, 7, most);
    const float y = a.y + (b.y - a.y) * from, mid = y + (b.y - y) * 0.45f;
    d->AddRectFilledMultiColor(ImVec2(a.x, y), ImVec2(b.x, mid), none, none, dark, dark);
    d->AddRectFilled(ImVec2(a.x, mid), b, dark);
  }

  // The match of a kind as the server manager starts it. Its size, bots, name, password and router stay the host's own.
  static std::vector<int> AirMaps() { return {3, 0, 1, 2}; }  // the Coral Sea first, and the islands (bf/reborn/air_levels.h)
  static std::vector<int> LargeMaps() { return {kPmLargeMap, kPmArran}; }
  static std::vector<int> RushMaps() {  // the table's maps, in its order
    std::vector<int> out;
    for (const auto& r : bf::reborn::rush::kMaps)
      for (int m = 0; m < kPmMaps; ++m)
        if (std::string_view(r.title) == kPmMapTitles[size_t(m)]) out.push_back(m);
    return out;
  }
  void TakeKind(int kind) {
    pm_rush_tickets_ = bf::reborn::rush::kTickets;
    pm_mode_ = kind == kKindRush ? kPmRush : kind == kKindFlag ? 3 : kind == kKindAir ? 1 : kind == kKindLarge ? kPmLarge : 0;
    pm_event_ = kind == kKindReborn || kind == kKindFlag ? 3 : 0;
    if (!kNightOps) pm_event_ = 0;
    pm_times_ = 3, pm_round_order_ = 0;  // Night Ops and Daybreak, shuffled
    pm_tickets_ = 0, pm_captures_ = 3, pm_time_limit_ = 0, pm_weather_on_ = false;
    pm_order_ = kind == kKindRush ? RushMaps() : kind == kKindAir ? AirMaps() : kind == kKindLarge ? LargeMaps() : std::vector<int>{0, 1, 2};
    pm_order_time_.assign(pm_order_.size(), 0);
  }
  int KindNow() const {  // -1: none of them
    if (pm_tickets_ || pm_time_limit_ || pm_weather_on_) return -1;
    if (pm_mode_ == 1 && !pm_event_ && pm_order_ == AirMaps()) return kKindAir;
    // (A match that was kept before the Isle of Arran came has the sea alone.)
    if (pm_mode_ == kPmLarge) return pm_event_ || (pm_order_ != LargeMaps() && pm_order_ != std::vector<int>{kPmLargeMap}) ? -1 : int(kKindLarge);
    if (pm_mode_ == kPmRush) return pm_event_ || pm_rush_tickets_ != bf::reborn::rush::kTickets || pm_order_ != RushMaps() ? -1 : int(kKindRush);
    if (pm_order_ != std::vector<int>{0, 1, 2}) return -1;
    if (pm_mode_ == 0 && !pm_event_) return kKindClassic;
    if (pm_event_ != (kNightOps ? 3 : 0) || (pm_event_ && (pm_times_ != 3 || pm_round_order_))) return -1;
    return pm_mode_ == 0 ? kKindReborn : pm_mode_ == 3 && pm_captures_ == 3 ? kKindFlag : -1;
  }

  // ---- the page's own state
  int cm_skill_ = 1;         // the bots': kSkills (bots.cpp bf_bots_difficulty)
  static constexpr const char* kSkills[] = {N_("Recruit"), N_("Regular"), N_("Veteran"), N_("Elite")};
  enum CmZone { kCmCards, kCmList, kCmHost };
  int cm_zone_ = kCmCards, cm_card_ = 0, cm_row_ = 0, cm_host_ = 0;
  float cm_scroll_ = 0, cm_shown_ = 0;
  bool cm_wheel_ = false, cm_head_ = false;
  bool cm_own_ = false;  // a match of the player's own is kept
  int cm_skip_ = 0;      // the click that opened the page is none on it

  void OpenCustomMatch() {
    page_ = Page::kPrivateMatch, pm_row_ = 0, pm_error_.clear();
    LoadPrivateMatchChoices();
    CmReset();
  }
  void CmReset() {
    cm_zone_ = kCmCards, cm_row_ = 0, cm_host_ = 0, cm_scroll_ = cm_shown_ = 0;
    const int now = KindNow();
    cm_card_ = now < 0 ? kPresets : KindCard(now);
    cm_own_ = settings_.Get("custom_match_own_mode", "") != "";
    if (now < 0) CmKeepOwn();
  }
  // The Christmas event (christmas_host.h), from the offline page alone.
  void OwnEvent(PrivateMatchOptions& options) const { options.christmas = pm_christmas_; }
  int MatchPlace() const { return CmPlace() + (page_ == Page::kOffline ? 1 + off_kind_ + 8 * (off_bots_ + 128 * (off_skill_ + 4 * off_map_)) : 0); }
  int CmPlace() const { return page_ == Page::kPrivateMatch ? cm_zone_ * 1000 + (cm_zone_ == kCmCards ? cm_card_ : cm_zone_ == kCmList ? cm_row_ : cm_host_) : 0; }

  // The player's own match: kept beside the kinds, so that trying one of them loses nothing.
  static const std::vector<const char*>& CmOwnKeys() {
    static const std::vector<const char*> kKeys = {
        "mode", "event", "reborn_times", "reborn_order", "tickets", "rush_tickets", "captures", "time_limit", "rotation_order", "rotation_times", "weather_custom",
        "dynamic_storm", "storm_type", "weather_preset", "day_night", "time", "day_minutes", "cloud_cover", "cloud_rate", "weather", "fog",
        "ground_fog", "wind", "wind_manual", "cloud_height"};
    return kKeys;
  }
  void CmKeepOwn() {
    SavePrivateMatchChoices();
    for (const char* k : CmOwnKeys()) settings_.values[std::string("custom_match_own_") + k] = settings_.Get(std::string("private_match_") + k, "");
    settings_.Save();
    cm_own_ = true;
  }
  void CmTakeCard(int card) {
    if (card < kPresets) {
      TakeKind(CardKind(card));
    } else if (cm_own_) {
      // What it does not have is as new, and not empty: a match kept by an older version knows nothing of what came later.
      for (const char* k : CmOwnKeys())
        if (const auto it = settings_.values.find(std::string("custom_match_own_") + k); it != settings_.values.end()) settings_.values[std::string("private_match_") + k] = std::string(it->second);
        else settings_.values.erase(std::string("private_match_") + k);
      LoadPrivateMatchChoices();
    } else {
      return;
    }
    PmFitOrder(), SavePrivateMatchChoices();
    cm_card_ = card, pm_error_.clear();
    REXLOG_INFO("BF custom match: {} taken", card < kPresets ? Kind(CardKind(card)).name : "the player's own");
  }
  void CmChanged() {
    if (const int now = KindNow(); now >= 0) cm_card_ = KindCard(now), SavePrivateMatchChoices();
    else cm_card_ = kPresets, CmKeepOwn();
    pm_error_.clear();
  }

  // A label in sentence case, German too: kit::Sentence leaves German in capitals for its nouns. Here each word keeps its
  // first letter large but for the few of these labels that are no nouns.
  static std::string CmCase(const std::string& t) {
    if (lang::Current() != lang::Lang::kGerman) return kit::Sentence(t);
    for (const char c : t)
      if (c >= 'a' && c <= 'z') return t;
    static constexpr const char* kLow[] = {"dauert", "eigene", "leicht", "l\xC3\xA4uft", "mittel", "nacheinander", "stark", "the", "und", "voll", "zeigen", "zum"};
    std::string out, word;
    const auto put = [&] {
      std::string low;
      for (size_t i = 0; i < word.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(word[i]);
        const bool umlaut = i > 0 && static_cast<unsigned char>(word[i - 1]) == 0xC3 && c >= 0x80 && c <= 0x9E;
        low += umlaut ? char(c + 0x20) : c >= 'A' && c <= 'Z' ? char(c + 32) : word[i];
      }
      const bool is_low = !out.empty() && std::any_of(std::begin(kLow), std::end(kLow), [&](const char* w) { return low == w; });
      const size_t head = word.empty() ? 0 : static_cast<unsigned char>(word[0]) == 0xC3 ? 2 : 1;
      out += is_low ? low : word.substr(0, head) + low.substr(std::min(head, low.size()));
      word.clear();
    };
    for (const char c : t) {
      if (c == ' ' || c == '-' || c == '(' || c == ')') put(), out += c;
      else word += c;
    }
    put();
    return out;
  }

  // ---- the rows
  // The modes as they are written in a sentence, in the order of kPmModeNames: no change of letters puts the capitals of a name right.
  static constexpr const char* kCmModeNames[] = {N_("Conquest"), N_("Air Superiority"), N_("All modes"), N_("Capture the Flag"), N_("Large Conquest"), N_("Rush")};
  static_assert(std::size(kCmModeNames) == std::size(kPmModeNames));
  enum CmSection { kCmGame, kCmMaps, kCmBots, kCmServer, kCmWeather, kCmSections };
  static constexpr const char* kCmSectionNames[] = {N_("The match"), N_("Maps, in the order they play"), N_("Bots"), N_("Your server"), N_("Weather and time")};
  static constexpr int kCmSkill = 60, kCmMap = 61, kCmMapTime = 62, kCmAddMap = 63;  // beside Reborn's kPm rows
  struct CmRow {
    int id, section, at = -1;  // at: a map's place
    std::string name, value;
    enum What { kSteps, kSwitch, kSlider, kText, kPress } what = kSteps;
    bool can = true;
    std::string note;
  };
  bool CmDuplicates() const { return PmRoundList(); }  // rounds of one's own: a map more than once
  std::vector<CmRow> CmRows() {
    std::vector<CmRow> out;
    const auto put = [&](int id, int section, std::string value, CmRow::What what = CmRow::kSteps, std::string name = {}, int at = -1) -> CmRow& {
      return out.emplace_back(CmRow{id, section, at, name.empty() ? id == kPmRate ? std::string(TR("Cloud speed")) : id == kPmDayLen ? TR("Length of a day") : CmCase(PmTitle(id)) : std::move(name), std::move(value), what});
    };
    const auto on_off = [](bool on) { return CmCase(on ? TR("ON") : TR("OFF")); };
    // The match
    put(kPmMode, kCmGame, TR(kCmModeNames[pm_mode_]), CmRow::kSteps, CmCase(TR("GAME MODE")));
    if (kNightOps) {
      put(kPmType, kCmGame, pm_event_ == 0 && pm_weather_on_ ? CmCase(TR("YOUR OWN WORLD")) : CmCase(TR(kPmTypeNames[pm_event_])), CmRow::kSteps, TR("World"));
      if (pm_event_ == 3) put(kPmRoundTimes, kCmGame, CmCase(PmTimesSaid())), put(kPmRoundOrder, kCmGame, CmCase(PmRoundOrderSaid()));
    }
    put(kPmSize, kCmGame, TRF("{} players", pm_size_), CmRow::kSteps, TR("Size")).can = pm_mode_ != kPmLarge && pm_mode_ != kPmRush;
    if (pm_mode_ == kPmRush) {
      put(kPmTickets, kCmGame, std::to_string(pm_rush_tickets_), CmRow::kSteps, TR("Attackers' tickets"));
    } else if (pm_mode_ == 3) {
      put(kPmTickets, kCmGame, std::to_string(pm_captures_));
    } else {
      const int own = pm_mode_ == 1 ? 100 : pm_mode_ == kPmLarge ? bf::reborn::large_conquest::kOwnTickets : 130;
      put(kPmTickets, kCmGame, pm_tickets_ > 0 ? std::to_string(pm_tickets_) : pm_tickets_ < 0 ? pm_mode_ == 2 ? std::string(TR("Map default")) : TRF("Map default, {}", own)
                               : pm_mode_ == 2 ? std::string(TR("Automatic")) : TRF("Automatic, {}", PmAutoTickets(own)));
    }
    put(kPmTimeLimit, kCmGame, pm_time_limit_ ? TRF("{} minutes", pm_time_limit_) : std::string(TR("No limit")));
    // The maps
    const int n = int(pm_order_.size());
    pm_order_time_.resize(size_t(n), 0);
    int allowed = 0;
    for (int m = 0; m < kPmMaps; ++m) allowed += PmMapInMode(pm_mode_, m);
    for (int k = 0; k < n; ++k) {
      put(kCmMap, kCmMaps, MapShown(kPmMapTitles[pm_order_[size_t(k)]]), CmRow::kSteps, TRF("Map {}", k + 1), k).can = allowed > 1;
      if (CmDuplicates()) put(kCmMapTime, kCmMaps, CmCase(PmTimeName(pm_order_time_[size_t(k)])), CmRow::kSteps, TRF("Time of map {}", k + 1), k);
    }
    if (CmDuplicates() ? n < kPmMostRounds : n < allowed) put(kCmAddMap, kCmMaps, "", CmRow::kPress, TR("Add a map"));
    // The bots
    put(kPmBots, kCmBots, pm_bots_ ? std::to_string(pm_bots_) : std::string(TR("None")), CmRow::kSlider, TR("Bots"));
    put(kCmSkill, kCmBots, TR(kSkills[cm_skill_]), CmRow::kSteps, TR("Skill")).can = pm_bots_ > 0;
    // The server
    const std::string me = settings_.Get("player_name", "");
    put(kPmName, kCmServer, pm_name_, CmRow::kText).note = me.empty() ? "Custom match" : me + "'s match";
    put(kPmPassText, kCmServer, PmPassShown(pm_pass_), CmRow::kText).note = TR("None: anyone can join");
    put(kPmListed, kCmServer, on_off(pm_listed_), CmRow::kSwitch);
    put(kPmTick, kCmServer, pm_tick_ == 60 ? "60 Hz" : TRF("{} Hz, as on the console", pm_tick_));
    put(kPmUpnp, kCmServer, on_off(pm_upnp_), CmRow::kSwitch, TR("Open the port on your router"));
    if (!pm_upnp_) put(kPmPort, kCmServer, pm_port_text_, CmRow::kText);
    // Weather and time
    put(kPmWeatherOn, kCmWeather, on_off(pm_weather_on_), CmRow::kSwitch, TR("Custom weather"));
    if (!pm_weather_on_) return out;
    const auto slider = [&](int id) {
      std::string text = PmSlideText(id);
      if (text.ends_with(" M")) text.back() = 'm';  // metres
      put(id, kCmWeather, text, CmRow::kSlider);
    };
    if (pm_event_) {  // an event's rounds set the rest
      for (const int id : {kPmRate, kPmCloudHeight, kPmWind}) slider(id);
      return out;
    }
    slider(kPmTime);
    put(kPmDayNight, kCmWeather, on_off(pm_dn_), CmRow::kSwitch);
    if (pm_dn_) slider(kPmDayLen);
    if (PmCategoriesOn()) {
      const bool none = pm_line_ == ::weathersphere::kLineCustom;
      const std::string custom = CmCase(TR("CUSTOM"));
      put(kPmCategory, kCmWeather, none ? custom : CmCase(TR(kPmCategoryNames[PmCategory()])));
      if (!none && PmCategory() != ::weathersphere::kCategoryClear) put(kPmLine, kCmWeather, CmCase(TR(kPmLineNames[std::clamp(pm_line_, 0, ::weathersphere::kLineCount - 1)])));
      if (PmStormLine())
        put(kPmLevel, kCmWeather, pm_level_ == ::weathersphere::kLevelCustom ? custom : CmCase(TR(kPmLevelNames[std::clamp(pm_level_, 0, ::weathersphere::kLevelCount - 1)])));
    } else {
      put(kPmStormType, kCmWeather, CmCase(TR(kPmStormTypeNames[pm_storm_type_])));
    }
    for (const int id : {kPmCloud, kPmRate, kPmCloudHeight, kPmWeather}) slider(id);
    put(kPmStorm, kCmWeather, on_off(pm_storm_), CmRow::kSwitch);
    for (const int id : {kPmWind, kPmFog, kPmGroundFog}) slider(id);
    return out;
  }
  std::string CmAbout(const CmRow& r) const {
    switch (r.id) {
      case kPmMode:
        switch (pm_mode_) {
          case kPmRush: return TR(Kind(kKindRush).about);
          case kPmLarge: return TR(Kind(kKindLarge).about);
          case 1: return TR(Kind(kKindAir).about);
          case 2: return TR("The four maps of 2009 in one list: Conquest on the islands, planes over the Coral Sea. Capture the Flag, Large Conquest and Rush are modes of their own.");
          case 3: return pm_captures_ == 3 ? TR(Kind(kKindFlag).about) : TR("Take the enemy's flag out of their base and bring it home to yours. On Guadalcanal, Wake Island and Iwo Jima.");
          default: return TR("Take the flags and hold them until the other team has no tickets left.");
        }
      // In Rush both rounds of a map have the same hour.
      case kPmType: return pm_mode_ == kPmRush ? TR("Classic is the original game by day. Night Ops is at night and Daybreak at sunrise, both with a storm that builds up. Reborn Operations switches between them with each map.")
                                               : TR("Classic is the original game by day. Night Ops is at night and Daybreak at sunrise, both with a storm that builds up. Reborn Operations switches between them each round.");
      case kPmRoundOrder: return pm_mode_ == kPmRush ? TR("Shuffled picks maps and times at random. Times in turn changes the time with each map. In order plays your own list below.")
                                                     : TR("Shuffled picks maps and times at random. Times in turn changes the time every round. In order plays your own list below.");
      case kCmMap: return pm_mode_ == kPmRush ? TR("Each map is two rounds. After the first one the sides change.") : TR("The map for this round. After the last map, the list starts again.");
      case kCmMapTime: return TR("The time of day for this map. In turn goes through the times one by one.");
      case kCmAddMap: return TR("Adds another map to the end of the list.");
      case kCmSkill: return TR("How quickly the bots spot you, react and aim. Bots never see through walls.");
      case kPmName: return TR("The name of your match in the server browser. Leave it empty to use your own name.");
      case kPmListed: return TR("On shows your match to everyone in the server browser. Off means only friends with your address can join.");
      case kPmWeatherOn: return pm_event_ ? TR("Set the wind and clouds yourself for every round. The time of day and the storms still come from the match type.")
                                          : TR("Choose the time of day, clouds, storms, wind and fog yourself. Your match is then listed under Reborn Operations.");
      case kPmUpnp: return TR("Lets players join over the internet. On asks your router to open the port for you. Off means you open the port below yourself.");
      case kPmSize: return pm_mode_ == kPmRush ? TR("Rush is always for 32 players.") : pm_mode_ == kPmLarge ? TR("Large Conquest is always for 64 players.") : TR("How many players fit in the match, bots included. The original game has 24.");
      case kPmRoundTimes: return TR("Which times of day the rounds use: night, sunrise or the normal daytime.");
      case kPmPassText: return TR("Players need this password to join. Leave it empty to let anyone in. Up to 24 characters, no spaces.");
      case kPmTickets: return pm_mode_ == kPmRush ? TR("How many tickets the attackers have. Every death of an attacker costs one. A base that falls fills them again.")
                             : pm_mode_ == 3 ? TR("How many flags a team has to capture to win. If the time runs out, the team with more captures wins.")
                                            : TR("How many tickets each team starts with. You lose one for every death, and more while the enemy holds most of the flags. Automatic gives larger matches more tickets.");
      case kPmTimeLimit: return pm_mode_ == kPmRush ? TR("How long a round lasts. When the time runs out, the defenders win.") : TR("How long a round lasts. When the time runs out, the team with more tickets wins. With no limit, you play until one team has no tickets left.");
      case kPmBots: return TR("Computer players for both teams. They make room when real players join. Kills against bots count for your rank.");
      case kPmTick: return TR("How often the match updates each second. 60 feels more responsive. 30 is like the Xbox 360 version and easier on your PC and your connection.");
      case kPmPort: return TR("The port your match uses. If friends cannot join, open this UDP port on your router.");
      case kPmTime: return TR("The time of day when the match starts.");
      case kPmDayNight: return TR("Day turns into night while you play. Off keeps the time of day you set above.");
      case kPmDayLen: return TR("How many real minutes a full day and night take.");
      case kPmCloud: return TR("How much of the sky is covered by clouds.");
      case kPmRate: return TR("How fast the clouds change shape. Lower looks calmer and more natural.");
      case kPmCloudHeight: return TR("How high the clouds are above the sea. Set it low and planes can fly through them and hide in them.");
      case kPmWeather: return TR("From clear skies to a full storm. Rain starts at about 55%, lightning above 60%.");
      case kPmStorm: return TR("The weather builds up to a full storm and then calms down again. This takes the whole match time, or 30 minutes if there is no time limit.");
      case kPmStormType: return TR("A thunderstorm brings heavy rain and lightning. A hurricane has a calm centre with the storm turning around it.");
      case kPmCategory: return TR("Pick a type and the settings below are filled in for you. You can still change them. Dust is not finished yet.");
      case kPmLine: return TR("Adds a storm that fits the weather type: a thunderstorm or hurricane for rain, a blizzard for snow, a sandstorm for dust.");
      case kPmLevel: return TR("How strong the storm is. It changes to Custom when you adjust the settings below.");
      case kPmWind: return TR("How strong the wind is. It follows the weather until you change it here.");
      case kPmFog: return TR("Hides things that are far away. At 100% you can see about 1 km.");
      case kPmGroundFog: return TR("Low patches of fog that drift over the sea and the beaches.");
      default: return PmAbout(r.id);
    }
  }

  // ---- changes
  static int CmTurn(int at, int n, int by, bool round) { return round ? ((at + by) % n + n) % n : std::clamp(at + by, 0, n - 1); }
  // `round`: A or a click, which only go forward, begin again after the last one. Left and right stop there.
  void CmStep(const CmRow& r, int by, bool round) {
    if (!r.can) return;
    const auto in = [&](const auto& steps, int now) {
      const int n = int(std::size(steps));
      int at = 0;
      for (int k = 0; k < n; ++k)
        if (steps[k] == now) at = k;
      return steps[CmTurn(at, n, by, round)];
    };
    const auto near_in = [&](const auto& steps, int now) {
      const int n = int(std::size(steps));
      int at = 0;
      for (int k = 0; k < n; ++k)
        if (steps[k] <= now) at = k;
      return steps[CmTurn(at, n, by, round)];
    };
    switch (r.id) {
      case kPmMode: {
        static constexpr int kOrder[] = {0, 3, 1, kPmLarge, 2, kPmRush};
        const std::vector<int> before = pm_order_;
        pm_mode_ = in(kOrder, pm_mode_);
        PmFitOrder();
        // A mode of other maps begins with all it has. One map that was chosen on purpose stays where it can.
        if (before != pm_order_ && (pm_order_.size() < before.size() || !PmMapInMode(pm_mode_, before.front()))) {
          pm_order_.clear();
          for (int m = 0; m < kPmMaps; ++m)
            if (PmMapInMode(pm_mode_, m)) pm_order_.push_back(m);
          PmFitOrder();
        } else if ((pm_mode_ == 1 || pm_mode_ == kPmRush) && before.size() > 1) {
          pm_order_ = pm_mode_ == 1 ? AirMaps() : RushMaps(), PmFitOrder();  // the islands were in the list already, the sea's own map was not
        }
        break;
      }
      case kPmType: pm_event_ = CmTurn(pm_event_, 4, by, true), PmFitOrder(); break;
      case kPmRoundTimes: pm_times_ = in(kPmTimeSets, pm_times_); break;
      case kPmRoundOrder: pm_round_order_ = CmTurn(pm_round_order_, 3, by, true), PmFitOrder(); break;
      case kPmSize: {
        const bool full = pm_bots_ >= pm_size_;
        pm_size_ = in(bf1943::kServerSizes, pm_size_);
        pm_bots_ = full ? pm_size_ : std::min(pm_bots_, pm_size_);  // full of bots before, full of them after
        break;
      }
      case kPmTickets:
        if (pm_mode_ == kPmRush) pm_rush_tickets_ = near_in(kPmRushSteps, pm_rush_tickets_);
        else if (pm_mode_ == 3) pm_captures_ = near_in(kPmCaptureSteps, pm_captures_);
        else pm_tickets_ = kPmTicketSteps[CmTurn(PmTicketAt(pm_tickets_), int(std::size(kPmTicketSteps)), by, round)];
        break;
      case kPmTimeLimit: pm_time_limit_ = near_in(kPmTimeSteps, pm_time_limit_); break;
      case kCmMap: {
        int& here = pm_order_[size_t(r.at)];
        const int old = here;
        do here = (here + by + kPmMaps) % kPmMaps;
        while (!PmMapInMode(pm_mode_, here));
        if (!CmDuplicates())  // the map is somewhere else in the list: the two change places
          for (size_t k = 0; k < pm_order_.size(); ++k)
            if (int(k) != r.at && pm_order_[k] == here) pm_order_[k] = old;
        break;
      }
      case kCmMapTime: {
        int& t = pm_order_time_[size_t(r.at)];
        for (int i = 0; i < 4; ++i) {
          t = (t + by + 4) % 4;
          if (t == 0 || (pm_times_ >> (t - 1) & 1)) break;
        }
        break;
      }
      case kCmAddMap: {
        for (int m = 0; m < kPmMaps; ++m)
          if (PmMapInMode(pm_mode_, m) && (CmDuplicates() || !PmInOrder(m))) {
            pm_order_.push_back(m), pm_order_time_.push_back(0);
            break;
          }
        break;
      }
      case kPmBots: pm_bots_ = std::clamp(pm_bots_ + by, 0, pm_size_); break;
      case kCmSkill: cm_skill_ = CmTurn(cm_skill_, 4, by, round); break;
      case kPmListed: pm_listed_ = !pm_listed_; break;
      case kPmUpnp: pm_upnp_ = !pm_upnp_; break;
      case kPmTick: pm_tick_ = in(kPmTicks, pm_tick_); break;
      case kPmWeatherOn: pm_weather_on_ = !pm_weather_on_; break;
      case kPmDayNight:
        pm_dn_ = !pm_dn_;
        if (pm_dn_ && !pm_daylen_) pm_daylen_ = 24;
        break;
      case kPmStorm: pm_storm_ = !pm_storm_; break;
      case kPmStormType: pm_storm_type_ = 1 - pm_storm_type_; break;
      case kPmCategory: PmStepCategory(by); break;
      case kPmLine: PmStepLine(by); break;
      case kPmLevel: PmStepLevel(by); break;
      case kPmTime: pm_time_ = std::fmod(std::round(pm_time_ * 4.0f) / 4.0f + 24.0f + 0.25f * float(by), 24.0f); break;
      default:
        if (PmSlideRow(r.id)) {
          const float step = r.id == kPmCloudHeight ? 50.0f : 5.0f;
          PmSlideSet(r.id, PmSlideGet(r.id) + step * float(by), false);
          if (r.id == kPmDayLen) pm_daylen_ = std::max(pm_daylen_, 5);
        }
    }
    CmChanged();
  }
  void CmTakeOut(int at) {
    if (pm_order_.size() < 2 || at < 0 || at >= int(pm_order_.size())) return;
    pm_order_time_.resize(pm_order_.size(), 0);
    pm_order_.erase(pm_order_.begin() + at), pm_order_time_.erase(pm_order_time_.begin() + at);
    CmChanged();
  }
  void CmHost(bool lan) {
    pm_lan_ = lan, pm_offline_ = false;
    REXLOG_INFO("BF custom match: hosted {} ({}, {})", lan ? "on LAN" : "online", cm_card_ < kPresets ? Kind(CardKind(cm_card_)).name : "the player's own", PmHeadline());
    HostPrivateMatch();
  }

  // ---- drawing
  void CmCards(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, bool live) {
    const kit::Fonts& f = kit::GetFonts();
    const int n = kPresets + 1, now = KindNow() < 0 ? kPresets : KindCard(KindNow());
    const bool here = cm_zone_ == kCmCards;
    if (here && (in.left || in.right)) cm_card_ = CmTurn(cm_card_, n, in.left ? -1 : 1, true);
    const float gap = st(10), x0 = st.P(43, 0).x, w = (st.P(1237, 0).x - x0 - gap * float(n - 1)) / float(n);
    int take = -1;
    for (int i = 0; i < n; ++i) {
      const bool own = i == kPresets, on = i == now, cur = here && i == cm_card_;
      const ImVec2 a(x0 + float(i) * (w + gap), st.P(0, 141).y), b(a.x + w, st.P(0, 262).y);
      const bool over = live && ImGui::IsMouseHoveringRect(a, b);
      if (over && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) cm_zone_ = kCmCards, cm_card_ = i;
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) take = i;
      const bool empty = own && !cm_own_;
      if (own) {
        const float half = (a.x + b.x) * 0.5f, my = (a.y + b.y) * 0.5f;
        static constexpr const char* kMaps[] = {"maps/wake-day", "maps/guadalcanal-dawn", "maps/iwo-night", "maps/coral-day"};
        for (int k = 0; k < 4; ++k)
          KindPicture(d, ImVec2(k % 2 ? half + st(1) : a.x, k / 2 ? my + st(1) : a.y), ImVec2(k % 2 ? b.x : half - st(1), k / 2 ? b.y : my - st(1)), kMaps[k], 0.5f);
      } else {
        KindPicture(d, a, b, Kind(CardKind(i)).picture, Kind(CardKind(i)).middle);
      }
      KindShade(d, a, b, 0.25f, 215);
      if (!cur && !on) d->AddRectFilled(a, b, IM_COL32(10, 11, 7, empty ? 130 : 60));
      const std::string name = own ? TR("YOUR OWN") : TR(Kind(CardKind(i)).name), line = own ? empty ? TR("Change anything below") : TR("The last one you made") : TR(Kind(CardKind(i)).line);
      const float x = a.x + st(12), room = b.x - st(12) - x;
      const float cap = PanelCap(kit::GameFont::kHeadline, st(19), name, room);
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x, b.y - st(45)), kit::kCream, name);
      GfxText(d, f.ui, st(18.5f), x, b.y - st(13), kit::glass::kInk2, line, room);
      if (on) {
        const ImVec2 c(b.x - st(18), a.y + st(18));
        d->AddCircleFilled(c, st(12), kit::kGreen, 24), GfxTick(d, c, st(6), kit::kCream);
      }
      d->AddRect(a, b, cur ? kit::kStamp : on ? kit::kGreenBright : IM_COL32(241, 234, 211, 60), 0, 0, cur ? st(3) : on ? st(2) : 1.0f);
    }
    if (here && in.accept) take = cm_card_, in.accept = false;
    if (take < 0) return;
    if (take == kPresets && !cm_own_) {  // nothing kept yet: on to the settings, where it comes from
      cm_card_ = take, cm_zone_ = kCmList;
      return;
    }
    CmTakeCard(take);
    if (device_ != Device::kKeyboard || accept_from_key_) cm_zone_ = kCmHost, cm_host_ = 0;  // one more press hosts it
  }

  void CmList(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, const std::vector<CmRow>& rows, ImVec2 a, ImVec2 b, bool live) {
    const kit::Fonts& f = kit::GetFonts();
    ScenePanel(d, a, b, st.u, 214);
    const int count = int(rows.size());
    const bool here = cm_zone_ == kCmList, moved = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
    const float top = a.y + 1, view = b.y - a.y - 2, head = st(32), line = st(37);
    std::vector<float> at(size_t(count), 0.0f);
    float total = 0;
    for (int i = 0; i < count; ++i) {
      if (i == 0 || rows[size_t(i)].section != rows[size_t(i - 1)].section) total += head;
      at[size_t(i)] = total, total += line;
    }
    total += st(6);
    const auto first = [&](int i) { return i == 0 || rows[size_t(i)].section != rows[size_t(i - 1)].section; };
    const bool over_list = live && ImGui::IsMouseHoveringRect(a, b);
    if (over_list && io.MouseWheel != 0) cm_scroll_ -= io.MouseWheel * line * 2, cm_wheel_ = true;
    if (in.up || in.down || in.left || in.right || in.accept || in.prev_tab || in.next_tab) cm_wheel_ = false;
    if (here && !cm_wheel_ && !moved) {
      const float y = at[size_t(cm_row_)], lead = first(cm_row_) ? head : line * 0.5f;
      if (cm_head_) cm_scroll_ = y - head;
      if (y - lead < cm_scroll_) cm_scroll_ = y - lead;
      if (y + line * 1.5f - cm_scroll_ > view) cm_scroll_ = y + line * 1.5f - view;
    }
    cm_head_ = false;
    cm_scroll_ = std::clamp(cm_scroll_, 0.0f, std::max(0.0f, total - view));
    cm_shown_ += (cm_scroll_ - cm_shown_) * (1 - std::exp(-PanelStep(io) * 22));
    if (std::fabs(cm_scroll_ - cm_shown_) < 0.5f) cm_shown_ = cm_scroll_;
    const float x0 = a.x + st(19), x1 = b.x - st(18);
    const std::string caret = std::fmod(ImGui::GetTime(), 1.0) < 0.5 ? "_" : " ";
    int step = 0, step_row = -1, out = -1;
    bool round = false;
    d->PushClipRect(ImVec2(a.x, top), ImVec2(b.x, b.y - 1), true);
    for (int i = 0; i < count; ++i) {
      const CmRow& r = rows[size_t(i)];
      const float y = top + at[size_t(i)] - cm_shown_, my = y + line * 0.5f;
      if (first(i)) {
        GfxTyped(d, st(13), a.x + st(17), y - head * 0.5f + st(1), kit::kGold, TR(kCmSectionNames[r.section]), x1 - x0);
        PanelRule(d, st, a.x + 1, b.x - 1, y - 1);
      }
      if (y + line < top || y > b.y) continue;
      const ImVec2 r0(a.x + 1, y), r1(b.x - 1, y + line);
      const bool hover = over_list && ImGui::IsMouseHoveringRect(r0, r1), clicked = hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
      if ((hover && moved && pm_drag_ < 0) || clicked) cm_zone_ = kCmList, cm_row_ = i;
      const bool sel = cm_zone_ == kCmList && cm_row_ == i;
      if (sel) PanelPaper(d, st, ImVec2(r0.x, r0.y + 1), ImVec2(r1.x - st(1), r1.y - 1), 1, true);
      const ImU32 ink = r.can ? sel ? kit::kInk : kit::glass::kInk : sel ? kit::paper::kInk3 : kit::glass::kInk3;
      float nx = x0 + (sel ? st(2) : 0);
      if (r.what == CmRow::kPress) {  // a plus before it
        d->AddLine(ImVec2(nx, my), ImVec2(nx + st(11), my), ink, st(1.8f)), d->AddLine(ImVec2(nx + st(5.5f), my - st(5.5f)), ImVec2(nx + st(5.5f), my + st(5.5f)), ink, st(1.8f));
        nx += st(20);
      }
      const float name_w = GfxText(d, f.ui, st(25), nx, my, ink, r.name, (x1 - x0) * 0.5f);
      float right = x1;
      // A map can go: a cross for the mouse, X on a controller.
      if (r.id == kCmMap && sel && pm_order_.size() > 1) {
        const ImVec2 c(x0 + (x1 - x0) * 0.45f, my);
        const bool on = std::fabs(io.MousePos.x - c.x) < st(14) && hover;
        const float s = st(5);
        if (on) d->AddCircleFilled(c, st(12), IM_COL32(34, 36, 27, 36), 24);
        d->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), kit::kStamp, st(2)), d->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x + s, c.y - s), kit::kStamp, st(2));
        if (on && clicked) {
          out = r.at;
          continue;
        }
      }
      if (r.what == CmRow::kText) {
        const bool typing = sel && live, hint = r.value.empty() && !typing;
        GfxText(d, f.ui_bold, st(25), right, my, hint ? sel ? kit::paper::kInk3 : kit::glass::kInk3 : ink, hint ? r.note : r.value + (typing ? caret : ""), (x1 - x0) * 0.55f, true);
        continue;
      }
      if (r.what == CmRow::kSwitch) {
        const bool on = r.id == kPmListed ? pm_listed_ : r.id == kPmUpnp ? pm_upnp_ : r.id == kPmWeatherOn ? pm_weather_on_ : r.id == kPmDayNight ? pm_dn_ : pm_storm_;
        const float w = st(36), h = st(18);
        const ImVec2 s0(right - w, my - h * 0.5f), s1(right, my + h * 0.5f);
        d->AddRectFilled(s0, s1, on ? kit::kGreen : sel ? IM_COL32(34, 36, 27, 90) : IM_COL32(241, 234, 211, 60), h * 0.5f);
        d->AddCircleFilled(ImVec2(on ? s1.x - h * 0.5f : s0.x + h * 0.5f, my), h * 0.5f - st(2.5f), kit::kCream, 20);
        GfxText(d, f.ui_bold, st(25), s0.x - st(10), my, ink, r.value, 0, true);
        if (clicked) step = 1, step_row = i;
        continue;
      }
      const bool turns = sel && r.can && r.what != CmRow::kPress;
      const float ar = st(5.2f), xr = right - st(6);
      if (turns) GfxArrow(d, ImVec2(xr, my), ar, 1, kit::kStamp), right -= st(19);
      const bool typed = pm_slide_edit_ == r.id && sel;
      const std::string shown = typed ? pm_slide_text_ + caret : r.value;
      const float w = std::max(GfxText(d, f.ui_bold, st(25), right, my, ink, shown, x1 - x0 - name_w - st(60), true), r.what == CmRow::kSlider ? st(58) : 0.0f);
      const float xl = right - w - st(13);
      if (turns) GfxArrow(d, ImVec2(xl, my), ar, -1, kit::kStamp);
      if (r.what == CmRow::kSlider) {
        const PmSlide s = r.id == kPmBots ? PmSlide{0, float(pm_size_), 1, float(pm_size_)} : PmSlideOf(r.id);
        const float t0 = a.x + (b.x - a.x) * 0.46f, t1 = x1 - st(130), got = r.id == kPmBots ? float(pm_bots_) : PmSlideGet(r.id);
        const float knob = t0 + (t1 - t0) * std::clamp((got - s.lo) / (s.hi - s.lo), 0.0f, 1.0f);
        d->AddRectFilled(ImVec2(t0, my - st(2.5f)), ImVec2(t1, my + st(2.5f)), sel ? IM_COL32(34, 36, 27, 50) : IM_COL32(241, 234, 211, 50), st(2.5f));
        d->AddRectFilled(ImVec2(t0, my - st(2.5f)), ImVec2(knob, my + st(2.5f)), sel ? kit::kGreen : kit::kGreenBright, st(2.5f));
        d->AddCircleFilled(ImVec2(knob, my), st(sel ? 7.0f : 5.5f), sel ? kit::kInk : kit::kCream, 24);
        if (clicked && io.MousePos.x > t0 - st(10) && io.MousePos.x < t1 + st(10)) pm_drag_ = r.id;
        if (live && pm_drag_ == r.id) {
          const float v = s.lo + (s.hi - s.lo) * std::clamp((io.MousePos.x - t0) / (t1 - t0), 0.0f, 1.0f);
          const bool other = r.id == kPmBots ? int(std::lround(v)) != pm_bots_ : true;
          if (r.id == kPmBots) pm_bots_ = int(std::lround(v));
          else PmSlideSet(r.id, v, false);
          if (other && PmSlideGet(r.id) != got) CmChanged();
          continue;
        }
      }
      if (!clicked) continue;
      if (turns && std::fabs(io.MousePos.x - xl) < st(13)) step = -1, step_row = i;
      else if (turns && std::fabs(io.MousePos.x - xr) < st(13)) step = 1, step_row = i;
      else if (r.what != CmRow::kSlider) step = 1, step_row = i, round = true;
    }
    d->PopClipRect();
    if (total > view) {
      const float bx = b.x - st(6), y0 = a.y + st(8), y1 = b.y - st(8), h = (y1 - y0) * view / total, y = y0 + (y1 - y0 - h) * cm_shown_ / (total - view);
      d->AddRectFilled(ImVec2(bx, y0), ImVec2(bx + st(3.5f), y1), IM_COL32(241, 234, 211, 30), st(2));
      d->AddRectFilled(ImVec2(bx, y), ImVec2(bx + st(3.5f), y + h), kit::kKhakiDim, st(2));
    }
    if (!live) return;
    if (here && step_row < 0) {
      const CmRow& r = rows[size_t(cm_row_)];
      if (r.what == CmRow::kPress ? in.accept : r.what != CmRow::kText && (in.left || in.right || (in.accept && r.what != CmRow::kSlider)))
        step_row = cm_row_, step = in.left ? -1 : 1, round = in.accept;
      if (in.x && r.id == kCmMap) out = r.at;
    }
    if (out >= 0) CmTakeOut(out);
    else if (step_row >= 0) CmStep(rows[size_t(step_row)], step, round);
  }

  // What the chosen thing is, and the whole match in two lines at the foot.
  void CmPaper(ImDrawList* d, const Stage& st, const std::vector<CmRow>& rows, ImVec2 a, ImVec2 b) {
    const kit::Fonts& f = kit::GetFonts();
    GfxSheet(d, st, a, b);
    const float x = a.x + st(18), x1 = b.x - st(18), wrap = x1 - x;
    std::string title, text, picture;
    float middle = 0.5f;
    if (cm_zone_ == kCmCards) {
      const bool own = cm_card_ == kPresets;
      title = own ? TR("YOUR OWN") : TR(Kind(CardKind(cm_card_)).name);
      text = !own ? TR(Kind(CardKind(cm_card_)).about) : cm_own_ ? TR("Your changes are saved here, even if you try another kind of match.")
                                                       : TR("Change anything in the list below, and it is saved here as your own match.");
    } else if (cm_zone_ == kCmHost) {
      title = cm_host_ == 2 ? Upper(TR("Run your own server")) : cm_host_ ? TR("HOST ON LAN") : TR("HOST ONLINE");
      text = cm_host_ == 2 ? TR("Want a server that stays online when you stop playing? Our free server package runs on Windows, Linux and Docker. It needs no graphics card.")
             : cm_host_    ? TR("For players on your home network, or just for you. No internet needed. Others find your match in the LAN tab of the server browser.")
             : pm_listed_ ? TR("Everyone can find your match in the server browser. It runs on your PC and ends when you leave.")
                          : TR("Only friends with your address can join. You can copy it in the pause menu. The match runs on your PC and ends when you leave.");
    } else {
      const CmRow& r = rows[size_t(cm_row_)];
      title = Upper(r.name), text = CmAbout(r);
      if (r.id == kCmMap) picture = std::string("maps/") + kPmMapKeys[pm_order_[size_t(r.at)]] + "-day", title = Upper(MapShown(kPmMapTitles[pm_order_[size_t(r.at)]]));
    }
    const bool error = !pm_error_.empty();
    if (error) title = TR("The match did not start"), title = Upper(title), text = pm_error_;
    float y = a.y + st(16);
    if (!picture.empty() && !error) {
      const ImVec2 p0(a.x + st(8), a.y + st(8)), p1(b.x - st(8), a.y + st(100));
      KindPicture(d, p0, p1, picture, middle), y = p1.y + st(12);
    }
    const float cap = PanelCap(kit::GameFont::kHeadline, st(21), title, wrap);
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x, y), error ? kit::kRed : kit::kInk, title);
    y += st(33);
    const float foot = b.y - st(76);
    float size = st(16.5f);
    while (size > st(11) && y + kit::WrappedHeight(f.ui, size, text, wrap) > foot - st(4)) size -= st(0.5f);
    kit::Wrapped(d, f.ui, size, ImVec2(x, y), kit::kInk, text, wrap);
    // The match
    PanelRule(d, st, a.x + st(12), b.x - st(12), foot);
    d->AddLine(ImVec2(x, foot), ImVec2(x1, foot), kit::kRule, 1.0f);
    const std::string kind = TR(kCmModeNames[pm_mode_]) + std::string(", ") + (pm_event_ == 0 && pm_weather_on_ ? CmCase(TR("YOUR OWN WORLD")) : CmCase(TR(kPmTypeNames[pm_event_])));
    std::string maps;
    for (const int m : pm_order_) maps += (maps.empty() ? "" : ", ") + MapShown(kPmMapTitles[m]);
    GfxText(d, f.ui_bold, st(21), x, foot + st(17), kit::kInk, kind, wrap);
    GfxText(d, f.ui, st(20), x, foot + st(38), kit::paper::kInk2, maps, wrap);
    GfxText(d, f.ui, st(20), x, foot + st(58), kit::paper::kInk2, pm_bots_ ? TRF("{} players, {} of them bots until others join", pm_size_, pm_bots_) : TRF("{} players, no bots", pm_size_), wrap);
  }

  // The two ways to host, and under them where the server package is. Gives 0 online, 1 on LAN, 2 the package's page, -1 none.
  int CmHosts(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, bool live) {
    const kit::Fonts& f = kit::GetFonts();
    int go = -1;
    for (int i = 0; i < 2; ++i) {
      const ImVec2 a = st.P(812, i ? 597.0f : 553.0f), b = st.P(1237, i ? 627.0f : 593.0f);
      const bool over = live && ImGui::IsMouseHoveringRect(a, b);
      if (over && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) cm_zone_ = kCmHost, cm_host_ = i;
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) go = i;
      const bool sel = cm_zone_ == kCmHost && cm_host_ == i;
      const float my = (a.y + b.y) * 0.5f;
      if (i == 0) d->AddRectFilled(a, b, sel || over ? kit::glass::kYellowHover : kit::kGreen), d->AddRectFilled(ImVec2(a.x, b.y - st(3)), b, kit::kGreenShadow);
      else ScenePanel(d, a, b, st.u, 230), d->AddRectFilled(a, b, IM_COL32(241, 234, 211, sel ? 40 : 14));
      if (sel) d->AddRect(a, b, kit::kCream, 0, 0, st(2.5f));
      const std::string name = i ? TR("HOST ON LAN") : TR("HOST ONLINE");
      const std::string line = i ? TR("No internet needed") : !pm_listed_ ? TR("By your address only") : pm_pass_.empty() ? TR("In the server browser, for all") : TR("In the server browser, with a password");
      const float cap = st(i ? 16 : 19), x = a.x + st(18);
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x, my - cap * 0.5f), kit::kCream, name);
      const float nw = kit::GameTextWidth(kit::GameFont::kHeadline, cap, name);
      const kit::Button key = sel ? kit::Button::kA : kit::Button::kStart;
      float end = b.x - st(14);
      if (sel || i == 0) {
        const std::string k = sel ? std::string("Enter") : std::string("P");
        const float gw = kit::Glyph(nullptr, PromptStyle(), key, k, ImVec2(0, 0), st(21), false);
        kit::Glyph(d, PromptStyle(), key, k, ImVec2(end - gw, my), st(21)), end -= gw + st(10);
      }
      GfxText(d, f.ui, st(20), end, my, i ? kit::glass::kInk2 : kit::kCream, line, end - x - nw - st(12), true);
    }
    {
      const ImVec2 a = st.P(812, 630), b = st.P(1237, 650);
      const bool over = live && ImGui::IsMouseHoveringRect(a, b);
      if (over && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) cm_zone_ = kCmHost, cm_host_ = 2;
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) go = 2;
      const bool sel = cm_zone_ == kCmHost && cm_host_ == 2;
      if (sel) d->AddRectFilled(a, b, IM_COL32(16, 18, 12, 230)), d->AddRect(a, b, kit::kCream, 0, 0, st(2));
      float end = b.x - st(14);
      if (sel) {
        const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kA, "Enter", ImVec2(0, 0), st(17), false);
        kit::Glyph(d, PromptStyle(), kit::Button::kA, "Enter", ImVec2(end - gw, (a.y + b.y) * 0.5f), st(17)), end -= gw + st(10);
      }
      GfxText(d, f.ui, st(17), a.x + st(18), (a.y + b.y) * 0.5f, sel ? kit::kCream : kit::glass::kInk2, TR("Want a server that is always online? Get the server package"), end - a.x - st(18));
    }
    if (cm_zone_ == kCmHost && in.accept) go = cm_host_, in.accept = false;
    return go;
  }

  void CustomMatchPage(ImDrawList* d, ImGuiIO& io, Input in) {
    if (!CustomPageOn()) return PrivateMatchPage(d, io, in);
    NotePage("custom match");
    const Stage st = StageOf(io);
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    if (pm_hosting_) {
      if (!JoinScreenOn()) MenuChrome(d, io, st, status, online_ok), ScenePanel(d, st.P(43, 141), st.P(600, 648), st.u, 214);
      return PrivateMatchStarting(d, st, in, st.P(43, 175), st.P(600, 648), st.P(612, 141), st.P(1237, 648));
    }
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) pm_drag_ = -1;
    PmFitOrder();
    const std::vector<CmRow> rows = CmRows();
    const int count = int(rows.size());
    cm_row_ = std::clamp(cm_row_, 0, count - 1);
    const bool keys = pm_edit_ >= 0;  // the keys on the screen have the input alone
    // What Reborn's own parts ask about the page: whether letters are typed into a row (PmTyping).
    const auto say_row = [&] {
      const CmRow& r = rows[size_t(cm_row_)];
      const bool list = cm_zone_ == kCmList;
      pm_tab_ = 0, pm_col_ = list && r.what == CmRow::kText ? 0 : 1, pm_row_ = r.id;
      if (!list || pm_slide_edit_ != r.id) pm_slide_edit_ = -1;
    };
    say_row();

    // ---- the prompts (first: a click on one is that button's press for the rest of the frame)
    const CmRow& now = rows[size_t(cm_row_)];
    std::vector<Cue> cues;
    if (keys) {
      cues = {{kit::Button::kA, TR("TYPE")}, {kit::Button::kX, TR("DELETE"), "Backspace"}};
      if (pm_edit_ == kPmPassText) cues.push_back({kit::Button::kY, pm_pass_shown_ ? TR("HIDE") : TR("SHOW"), "F2"});
      cues.push_back({kit::Button::kStart, TR("DONE"), "", true}), cues.push_back({kit::Button::kB, TR("CANCEL")});
    } else {
      const bool list = cm_zone_ == kCmList, text = list && now.what == CmRow::kText;
      if (cm_zone_ == kCmCards) cues.push_back({kit::Button::kA, TR("CHOOSE THIS MATCH")});
      else if (cm_zone_ == kCmHost) cues.push_back({kit::Button::kA, cm_host_ == 2 ? TR("OPEN THE WEB PAGE") : cm_host_ ? TR("HOST ON LAN") : TR("HOST ONLINE")});
      else if (now.what == CmRow::kPress) cues.push_back({kit::Button::kA, TR("ADD")});
      else if (!text && now.can) cues.push_back({now.what == CmRow::kSlider ? kit::Button::kDpad : kit::Button::kA, TR("CHANGE"), now.what == CmRow::kSlider ? "Left" : ""});
      else if (text && device_ != Device::kKeyboard) cues.push_back({kit::Button::kA, TR("EDIT")});
      if (text && now.id == kPmPassText) cues.push_back({kit::Button::kY, pm_pass_shown_ ? TR("HIDE") : TR("SHOW"), "F2"});
      if (list && now.id == kCmMap && pm_order_.size() > 1) cues.push_back({kit::Button::kX, TR("TAKE OUT")});
      if (!text) cues.push_back({kit::Button::kLB, ""}), cues.push_back({kit::Button::kRB, TR("JUMP TO A SECTION")});
      if (cm_zone_ != kCmHost) cues.push_back({kit::Button::kStart, TR("HOST ONLINE"), "P", true});
      cues.push_back({kit::Button::kB, TR("BACK")});
    }
    float ps = 15;
    while (ps > 9 && PromptsWidth(st, cues, ps) > st(kit::WatermarkOn() ? 880.0f : 1000.0f)) ps -= 0.5f;
    Prompts(d, st, st.P(43, 662), cues, in, ps);
    MenuFoot(d, st);
    if (ImGui::IsKeyPressed(ImGuiKey_F2, false) && (pm_edit_ == kPmPassText || (cm_zone_ == kCmList && now.id == kPmPassText))) in.y = true;

    const std::string title = Upper(TR("CUSTOM MATCH"));
    const float cap = PanelCap(kit::GameFont::kHeadline, st(27), title, st(420));
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(st.P(43, 0).x, st.P(0, 108).y - cap * 0.5f), kit::kCream, title);

    if (keys) {
      Input none;
      CmCards(d, io, st, none, false), CmList(d, io, st, none, rows, st.P(43, 274), st.P(800, 648), false);
      return PrivateMatchKeys(d, st, st.P(491, 141), st.P(1237, 648), in);
    }

    // ---- where one is
    const int zone = cm_zone_;
    if (zone == kCmCards) {
      if (in.down) cm_zone_ = kCmList, cm_row_ = 0, in.down = false;
      if (in.up) cm_zone_ = kCmHost, cm_host_ = 2, in.up = false;
    } else if (zone == kCmList) {
      if (in.up && --cm_row_ < 0) cm_row_ = 0, cm_zone_ = kCmCards;
      if (in.down && ++cm_row_ >= count) cm_row_ = count - 1, cm_zone_ = kCmHost, cm_host_ = 0;
    } else {
      if (in.up && --cm_host_ < 0) cm_host_ = 0, cm_zone_ = kCmList, cm_row_ = count - 1;
      if (in.down && ++cm_host_ > 2) cm_host_ = 2, cm_zone_ = kCmCards;
      if (in.left) cm_zone_ = kCmList;
    }
    if (zone != cm_zone_) in.up = in.down = in.left = in.right = false;
    if (in.prev_tab || in.next_tab) {  // the cards, the sections of the list, the two ways to host
      const int stops = kCmSections + 2, from = zone == kCmCards ? 0 : zone == kCmHost ? stops - 1 : 1 + now.section, to = CmTurn(from, stops, in.next_tab ? 1 : -1, true);
      cm_zone_ = to == 0 ? kCmCards : to == stops - 1 ? kCmHost : kCmList;
      if (cm_zone_ == kCmHost) cm_host_ = 0;
      for (int i = count - 1; i >= 0 && cm_zone_ == kCmList; --i)
        if (rows[size_t(i)].section == to - 1) cm_row_ = i, cm_head_ = true;
    }
    say_row();
    CmTyping(io, in, rows[size_t(cm_row_)]);

    // ---- the parts
    const bool on_row = cm_zone_ == kCmList;
    CmCards(d, io, st, in, true);
    CmList(d, io, st, in, rows, st.P(43, 274), st.P(800, 648), true);
    cm_row_ = std::clamp(cm_row_, 0, count - 1);
    // The rows may have changed in this frame: the paper speaks of those there are now.
    const std::vector<CmRow> after = CmRows();
    cm_row_ = std::min(cm_row_, int(after.size()) - 1);
    CmPaper(d, st, after, st.P(812, 274), st.P(1237, 544));
    const int go = CmHosts(d, io, st, in, true);
    if (go == 2 && !in.start) return OpenUrl("https://github.com/TekRantGaming/Battlefield-1943-Reborn#hosting-a-server");
    if (go >= 0 || in.start) return CmHost(go == 1);
    if (edit || (!keys && in.view)) return BeginAccount(false);
    if (on_row && in.accept && !accept_from_key_ && rows[size_t(std::min(cm_row_, count - 1))].what == CmRow::kText) return PmEditOpen(pm_row_);
    if (in.back) BackToMenu(kRowPrivateMatch, MainRowOf("CUSTOM MATCH")), pm_error_.clear();
  }

  // The keyboard: letters go straight into a name, digits into a slider's value (Enter takes them).
  void CmTyping(ImGuiIO& io, Input& in, const CmRow& r) {
    if (cm_zone_ != kCmList) return;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    const auto listen = [&] { g.PlatformImeData.WantTextInput = true, g.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID; };
    if (r.what == CmRow::kText) {
      listen();
      std::string& text = PmEditTarget(r.id);
      const std::string before = text;
      for (const ImWchar c : io.InputQueueCharacters)
        if (PmCharOk(r.id, unsigned(c)) && text.size() < PmMost(r.id)) text += char(c);
      if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !text.empty()) text.pop_back();
      if (text != before) SavePrivateMatchChoices();
      if (in.y && r.id == kPmPassText) pm_pass_shown_ = !pm_pass_shown_;
      if (accept_from_key_) in.accept = false;
      in.x = in.y = in.left = in.right = false;
      return;
    }
    if (!PmSlideRow(r.id)) return;
    listen();
    for (const ImWchar c : io.InputQueueCharacters) {
      if (!((c >= '0' && c <= '9') || c == ':' || c == '.')) continue;
      if (pm_slide_edit_ != r.id) pm_slide_edit_ = r.id, pm_slide_text_.clear();
      if (pm_slide_text_.size() < 6) pm_slide_text_ += char(c);
    }
    if (pm_slide_edit_ != r.id) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !pm_slide_text_.empty()) pm_slide_text_.pop_back();
    if (in.accept && !pm_slide_text_.empty()) {
      const size_t colon = pm_slide_text_.find(':');
      float v = float(std::atof(pm_slide_text_.c_str()));
      if (r.id == kPmTime && colon != std::string::npos) v = float(std::atoi(pm_slide_text_.c_str())) + float(std::atoi(pm_slide_text_.c_str() + colon + 1)) / 60.0f;
      PmSlideSet(r.id, v, true), CmChanged();
    }
    if (in.accept || in.back) pm_slide_edit_ = -1, in.accept = in.back = false;
    in.left = in.right = false;
  }
