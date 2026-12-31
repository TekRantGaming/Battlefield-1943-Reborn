  // The first start's box "your old stats" (docs/r2d/first-start.md): a player of the original on Xbox 360 or PlayStation 3 gives
  // the name they had then, and nothing else. The record that is found joins the soldier's Classic stats, under the name they have
  // just made or under the old one, which becomes the soldier's.
  //
  // A part of the menu class, in setup_page.inc. The look up, the claim and their words are Reborn's (game_menu_career.inc, old_ and
  // OldAsk): the servers let a record join a protected name only, so the choice protects it first (ProtectName).

  enum OldRow { kOldXbox, kOldPs3, kOldBox, kOldFind, kOldSkip, kOldPlayOld, kOldKeep, kOldOther, kOldAgain, kOldReport, kOldGoOn };
  bool old_turn_ = false;       // a name was chosen: it is protected, then the record joins it
  bool old_off_ = false;        // the old name is somebody else's here
  bool old_renamed_ = false;    // the soldier has another name than the one the game signed in with
  std::string old_before_;      // the soldier's name before the choice

  // There is something to ask: the servers can be asked, and a console is still free. (Before their answer: yes.)
  bool OldOffered() {
    if (!AccountOnline() || bf1943::EditorApp()) return false;
    if (old_step_ == kOldDone || settings_.Get("player_name_chosen", "") != "1") return true;
    const MyCareer& m = Career();
    return !m.ok || OldStatsOpen(m);
  }
  void OldBegin() {
    if (old_turn_ || old_step_ == kOldDone || old_step_ == kOldClaiming) return;
    const MyCareer& m = Career();
    osk_.open = false, old_setup_ = false, old_off_ = false;
    old_step_ = kOldEdit, old_said_.clear(), old_record_.clear(), old_bad_ = false;
    old_platform_ = OldHas(m, 1) && !OldHas(m, 0) ? 0 : 1;
    first_row_[int(First::kOld)] = old_platform_ ? kOldXbox : kOldPs3;
  }
  // The old name as a soldier can have it: what the consoles allowed and this game does not becomes a _. "" when it cannot be one.
  std::string OldAsSoldier() const {
    std::string name = JsonField(old_record_, "name");
    for (char& c : name)
      if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') c = '_';
    if (name.size() > size_t(kNameMax)) name.resize(size_t(kNameMax));
    return player_name::PlainChars(name) >= 3 && text_filter::NameAllowed(name) ? name : std::string();
  }
  static bool OldSame(const std::string& x, const std::string& y) {
    return x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), [](char p, char q) { return std::tolower(static_cast<unsigned char>(p)) == std::tolower(static_cast<unsigned char>(q)); });
  }
  void OldChoose(const std::string& name) {
    if (acct_busy_.load() || old_turn_) return;
    old_before_ = settings_.Get("player_name", "");
    old_said_.clear(), old_bad_ = false, old_turn_ = true;
    name_error_.clear(), acct_message_.clear(), acct_message_bad_ = false;
    REXLOG_INFO("BF first start: the old stats join {}", name == old_before_ ? "the new name" : "the old name");
    if (NameProtected() && name == old_before_) return;  // OldTurnTick goes on at once
    TagSwitch(false);
    name_text_ = name, np_pending_save_ = false, np_protect_ = true;
    ProtectName();
  }
  // Each frame: the name is protected now (its code was shown before this, when it is a new one), or it is not to be had.
  void OldTurnTick() {
    OldTick();
    if (!old_turn_ || acct_busy_.load() || np_card_ != 0 || first_at_ != First::kOld || page_ != Page::kSetup || prog_old_.busy.load()) return;
    const std::string now = settings_.Get("player_name", "");
    old_turn_ = false;
    if (NameProtected() && !acct_message_bad_ && name_error_.empty()) {
      old_renamed_ |= now != old_before_;
      acct_message_.clear();
      return OldAsk("career_claim", OldFields(), kOldClaiming);
    }
    // Not to be had: the soldier is who they were, and says so or tries again.
    const bool answered = np_protect_, other = !OldSame(now, old_before_) || !name_error_.empty();
    old_step_ = kOldFound, old_bad_ = true;
    old_said_ = !answered ? TR("No answer from the Reborn servers. Nothing is lost: try again in a moment.")
                : other   ? TRF("{} belongs to another player here. Keep the name you made: your old stats join it just the same.", name_text_)
                : !name_error_.empty() ? name_error_ : acct_message_;
    old_off_ |= answered && other;
    name_text_ = old_before_, name_error_.clear(), acct_message_.clear(), acct_message_bad_ = false, np_protect_ = true;
    if (now != old_before_) NameCommit();
    first_row_[int(First::kOld)] = old_off_ ? kOldKeep : kOldPlayOld;
  }
  // Letters for the old name: a keyboard's go in at once, a controller has our keys (these have a space and a dash).
  bool OldLetters(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in, int act) {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    g.PlatformImeData.WantTextInput = true;
    g.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID;
    const std::string was = old_name_;
    int& row = first_row_[int(First::kOld)];
    if (osk_.open) {
      std::string text = old_name_;
      d->PushClipRectFullScreen();
      if (OskDraw(d, io, st, in, text, 16, TR("Your name there"))) row = text.size() >= 2 ? kOldFind : kOldBox, settle_until_ = ImGui::GetTime() + 0.2;
      d->PopClipRect();
      old_name_.clear();
      for (const char ch : text)
        if (OldChar(ImWchar(static_cast<unsigned char>(ch)))) old_name_ += ch;
      if (old_name_ != was) old_said_.clear(), old_bad_ = false;
      return true;
    }
    for (const ImWchar ch : io.InputQueueCharacters)
      if (OldChar(ch) && old_name_.size() < 16) old_name_ += char(ch);
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !old_name_.empty()) old_name_.pop_back();
    if (paste::Pressed())
      for (const char ch : paste::Text())
        if (OldChar(ImWchar(static_cast<unsigned char>(ch))) && old_name_.size() < 16) old_name_ += ch;
    if (old_name_ != was) old_said_.clear(), old_bad_ = false, row = kOldBox;
    if (act == kOldBox && in.accept && !accept_from_key_) return OpenKeys(), true;
    return false;
  }
  // The record that was found: what the servers keep of it.
  void OldCard(ImDrawList* d, const Stage& st, ImVec2 r0, ImVec2 r1) {
    const kit::Fonts& f = kit::GetFonts();
    const std::string& r = old_record_;
    kit::Card(d, r0, r1, st.u);
    const int rank = std::clamp(int(JsonNumber(r, "rank")), 0, career::kTopRank);
    const float h = r1.y - r0.y, tx = r0.x + h * 0.98f, tw = r1.x - tx - st(14);
    RankInsignia(d, st, ImVec2(r0.x + h * 0.50f, (r0.y + r1.y) * 0.5f), h * 0.66f, rank);
    FitText(d, f.ui_bold, st(23), ImVec2(tx, r0.y + st(9)), kit::paper::kInk, JsonField(r, "name"), tw);
    FitText(d, kit::BodyFont(), st(13.5f), ImVec2(tx, r0.y + st(39)), kit::paper::kInk2, TRF("{} \xC2\xB7 rank {} \xC2\xB7 {}", career::RankName(rank), rank, PlatformName(OldPlatform(old_platform_))), tw);
    const std::pair<const char*, std::string> cols[] = {{TR("SCORE"), Thousands(JsonNumber(r, "score"))}, {TR("KILLS"), Thousands(JsonNumber(r, "kills"))},
                                                        {TR("K / D"), KdText(JsonNumber(r, "kills"), JsonNumber(r, "deaths"))}, {TR("TIME"), HoursMinutes(JsonNumber(r, "seconds"))}};
    for (int i = 0; i < 4; ++i) {
      const float x = tx + tw * 0.25f * float(i);
      FitText(d, f.typed, st(11.5f), ImVec2(x, r1.y - st(47)), kit::paper::kInk2, cols[i].first, tw * 0.25f - st(8));
      FitText(d, f.ui_bold, st(20), ImVec2(x, r1.y - st(33)), kit::paper::kInk, cols[i].second, tw * 0.25f - st(8));
    }
  }

  void OldBox(ImDrawList* d, ImGuiIO& io, const Stage& st, ImVec2 i0, ImVec2 i1, bool live, Input& in) {
    using I = FirstItem;
    std::vector<FirstItem> v;
    const MyCareer& m = Career(old_step_ == kOldDone ? 5 : 15);
    const bool found = old_step_ == kOldFound || old_step_ == kOldClaiming || old_step_ == kOldReporting, done = old_step_ == kOldDone || old_step_ == kOldReported;
    const bool wait = old_turn_ || old_step_ == kOldLooking || old_step_ == kOldClaiming || old_step_ == kOldReporting;
    const std::string mine = settings_.Get("player_name", ""), last = TR("Next is voice chat, the last step");
    const std::string name = found && !old_turn_ ? OldAsSoldier() : name_text_;
    int& row = first_row_[int(First::kOld)];
    if (done) {
      v.push_back({I::kCard, -1, "", ""});
      v.push_back({I::kText, -1, "", old_said_, "", -1, false, old_bad_});
      if (old_step_ == kOldDone && !OldHas(m, 1 - old_platform_))
        v.push_back({I::kRow, kOldOther, TRF("I PLAYED ON {} TOO", PlatformName(OldPlatform(1 - old_platform_))), TR("One old record from each console can join your name")});
      if (old_step_ == kOldReported) v.push_back({I::kRow, kOldAgain, TR("SEARCH AGAIN"), TR("With another name, or on the other console")});
      v.push_back({I::kRow, kOldGoOn, TR("CONTINUE"), last});
      if (row != kOldOther && row != kOldAgain) row = kOldGoOn;
    } else if (found) {
      const bool taken = JsonField(old_record_, "taken") == "true", same = OldSame(JsonField(old_record_, "name"), mine);
      const std::string busy = wait ? TR("ONE MOMENT...") : "";
      v.push_back({I::kCard, -1, "", ""});
      if (!old_said_.empty()) v.push_back({I::kText, -1, "", old_said_, "", -1, false, old_bad_});
      else if (taken) v.push_back({I::kText, -1, "", NameProtected() ? TR("Somebody has added this record already. If it is yours, report it: it is put on hold and a person looks at it.")
                                                                     : TR("Somebody has added this record already. If it is yours, protect your name and report it later under SOLDIER: a person looks at it."), "", -1, false, true});
      else v.push_back({I::kText, -1, "", same ? TR("Is this you? Then your old stats join your soldier. Your name is protected with it: free, no email, no password.")
                                               : TR("Is this you? Then choose the name you want to play under. Your old stats come with you either way, and the name is protected: free, no email, no password.")});
      if (taken && NameProtected()) v.push_back({I::kRow, kOldReport, !busy.empty() ? busy : TR("REPORT: THIS IS MY RECORD"), "", "", -1, !wait});
      if (!taken && !same) {
        const bool can = !name.empty() && !old_off_;
        v.push_back({I::kRow, kOldPlayOld, !busy.empty() && row == kOldPlayOld ? busy : TR("PLAY UNDER MY OLD NAME"),
                     name.empty() ? TR("A soldier cannot have that name here.") : old_off_ ? TR("Another player has it here.")
                     : name == JsonField(old_record_, "name") ? TRF("{} becomes your soldier name", name) : TRF("As {}: a name here has only letters, numbers and _", name), "", -1, can});
      }
      if (!taken) v.push_back({I::kRow, kOldKeep, !busy.empty() && (same || row == kOldKeep) ? busy : same ? TR("YES, THAT IS ME") : TR("KEEP MY NEW NAME"), TRF("You stay {}, and your old stats join it", old_turn_ ? old_before_ : mine)});
      v.push_back({I::kRow, kOldAgain, TR("THAT IS NOT ME"), TR("Search again"), "", -1, !wait});
    } else {
      const ProgCard::Claim* have = OldHas(m, old_platform_);
      v.push_back({I::kText, -1, "", TR("Did you play the original on Xbox 360 or PlayStation 3? Your old rank, medals and kills may still be there. You can bring them with you.")});
      v.push_back({I::kWarn, -1, TR("NO LOGIN NEEDED"), TR("You do not sign in to your old account. Just give us the name you had then: your gamertag or your PSN name. We never ask for its password or email."), "", 1});
      for (const int p : {1, 0}) v.push_back({I::kRow, p ? kOldXbox : kOldPs3, PlatformName(OldPlatform(p)), OldHas(m, p) ? TR("Part of your Classic stats.") : "", "", old_platform_ == p ? 5 : 4, !wait});
      v.push_back({I::kBox, kOldBox, old_platform_ ? TR("YOUR GAMERTAG THEN") : TR("YOUR PSN NAME THEN"), old_said_, "", -1, !wait && !have, old_bad_});
      v.push_back({I::kRow, kOldFind, wait ? TR("LOOKING...") : TR("FIND MY STATS"), TR("We do the rest"), "", -1, !wait && !have && old_name_.size() >= 2});
      v.push_back({I::kRow, kOldSkip, TR("SKIP"), TR("You can do this later under SOLDIER"), "", -1, !wait});
    }
    Input none;
    const int act = FirstItems(d, io, st, First::kOld, v, i0, i1, live, osk_.open ? none : in);
    if (!live) return;
    if (!wait && !found && !done && OldLetters(d, io, st, in, act)) return;
    if (wait) return;
    switch (act) {
      case kOldXbox: case kOldPs3: OldPick(act == kOldXbox), row = kOldBox; return;
      case kOldBox: if (accept_from_key_ && in.accept && old_name_.size() >= 2) OldAsk("career_look", OldFields(), kOldLooking); return;
      case kOldFind: old_off_ = false, OldAsk("career_look", OldFields(), kOldLooking); return;
      case kOldSkip: case kOldGoOn: FirstGo(First::kVoice); return;
      case kOldPlayOld: OldChoose(name); return;
      case kOldKeep: OldChoose(mine); return;
      case kOldReport: OldAsk("career_report", OldFields() + "|from the game: this record is mine", kOldReporting); return;
      case kOldOther: OldPick(1 - old_platform_); [[fallthrough]];
      case kOldAgain: old_step_ = kOldEdit, old_record_.clear(), old_said_.clear(), old_bad_ = false, row = kOldBox; return;
      default: break;
    }
    if (in.back) {
      if (found) old_step_ = kOldEdit, old_record_.clear(), old_said_.clear(), old_bad_ = false, row = kOldBox;
      else FirstGo(First::kSoldier, true);
    }
  }
