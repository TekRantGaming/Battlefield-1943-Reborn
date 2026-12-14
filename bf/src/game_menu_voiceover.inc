// The first start's narrator (TekRantGaming, 1 Dec 2026: his recorded voice lines, in all six languages, "for the
// language page and every onboarding screen"). Included inside GameMenu (game_menu.cpp) after game_menu_briefing.inc.
//
// - The language page: the flag the mouse comes over, or the one chosen with the keyboard or a controller, says
//   "Hello, recruit." in its language (language_selection.mp3); another flag cuts it and says its own.
// - Each onboarding step plays its own line in the player's language (the one chosen on the language page, which is
//   our menus' and the game's language from then on): 1 game files, 2 soldier name, 3 display, 4 graphics, 5 controls,
//   6 button prompts, 7 voice chat, 9 ready. Step 8, "Two ways to play", has its own narration
//   (game_menu_briefing.inc); the full screen shader page between steps 1 and 2 has no line.
// - Only the current screen's line is ever heard: another screen (next, back, the setup left) cuts it at once
//   (voiceover_audio.h), and the game files page's video tutorial stops it while its own sound plays.
// - No menu music under any voice line (these and the briefing's; TekRantGaming, 1 Dec 2026: "no music at all when
//   those voice clips are on", the -20 dB it had was still distracting): faded out in decibels over kDuckDown to
//   kMusicDuckDb, where it is silent, and brought back over kDuckUp once the voice ends or is cut (MusicDuck).
// - Its volume: Settings > Audio > Voice-over volume (bf_voiceover_volume) times the master volume; at 0 nothing
//   plays and the music is not lowered.
// - On or off (bf_voiceover; the user, 12 Dec 2026: "Have a way to disable the dumb voice over"): Settings > Audio >
//   Voice-over, or the VOICE-OVER chip at the top right of every page that speaks (VoiceOverChip). Off stops the line
//   at once; on again plays the screen's line from its start.
//
// The files: data/voice/<code>/<line>.mp3 (en, fr, de, it, es, ja), each with the .txt of what it says.

  static constexpr float kMusicDuckDb = -60.0f;  // under a voice: the fade's floor, where the music is silent (gain 0)
  static constexpr double kDuckDown = 0.35, kDuckUp = 1.2;  // seconds for the whole fade

  std::string vo_key_;     // the line asked for by the screen on show ("" none)
  bool vo_held_ = false;   // cut by the video tutorial: not started again until the screen changes
  float vo_gain_ = -1;     // the gain the playing line was given
  int lang_voice_card_ = -1, lang_voice_n_ = 0, lang_hover_card_ = -1;  // the language page's flag that speaks
  float music_duck_db_ = 0, music_duck_target_db_ = 0;
  double music_duck_at_ = -1;
  bool music_duck_logged_ = true;

  fs::path VoiceDir() const { return ExecutableDir() / "data" / "voice"; }
  // Master volume x Voice-over volume (Settings > Audio), 0 to 1.
  float VoiceGain() const {
    auto value = [this](const char* name, const char* fallback) {
      std::string v = settings_.Get(std::string("cvar.") + name, "");
      if (v.empty()) v = rex::cvar::GetFlagByName(name);
      return v.empty() ? std::string(fallback) : v;
    };
    if (value("bf_voiceover", "true") == "false") return 0.0f;  // turned off (Settings > Audio, or the chip)
    const float master = float(std::atof(value("bf_master_volume", "100").c_str()));
    const float voice = float(std::atof(value("bf_voiceover_volume", "100").c_str()));
    return std::clamp(master / 100.0f, 0.0f, 1.0f) * std::clamp(voice / 100.0f, 0.0f, 1.0f);
  }
  // BF_DEV_VOICEOVER_SILENT=1 (tests, the PC kept silent): the lines play at gain 0, so their start, length, end and
  // the music's ducking are the real ones in the log.
  static bool VoiceSilentTest() {
#if defined(BF_DEV_TOOLS)
    const char* v = std::getenv("BF_DEV_VOICEOVER_SILENT");
    return v && *v == '1';
#else
    return false;
#endif
  }

  // The language page (LanguagePage): `hovered` the card under the mouse (-1 none), `chosen` the one the keyboard,
  // controller or a click chose. A card the mouse comes onto speaks, and so does a newly chosen one; the same card
  // again speaks again only once its line has ended.
  void LanguageVoice(int hovered, int chosen, bool chosen_changed) {
    int want = -1;
    if (hovered >= 0 && hovered != lang_hover_card_) want = hovered;
    if (chosen_changed) want = chosen;
    if (lang_voice_card_ < 0 && want < 0) want = chosen;  // the page opened: the preselected language says hello
    lang_hover_card_ = hovered;
    if (want < 0) return;
    if (want == lang_voice_card_ && voiceover::Active()) return;
    lang_voice_card_ = want, ++lang_voice_n_;
  }

  // The line of the screen on show: its file name in data/voice/<code>/ without .mp3, or "" (no line there).
  std::string VoiceLineOfScreen() const {
    switch (page_) {
      case Page::kSetup: return settings_.Get("launcher_setup", "") == "done" ? "" : "onboarding_first_screen_game_files";
      case Page::kName: return name_setup_ ? "onboarding_soldier_name" : "";
      case Page::kSetupSettings: return setup_tab_ == 0 ? "display_settings" : setup_tab_ == 1 ? "graphics_settings" : "control_settings";
      case Page::kPrompts: return "button_prompts";
      case Page::kVoice: return "in_game_chat";
      case Page::kAllSet: return "end_of_onboarding";
      default: return "";
    }
  }

  // Every frame (game_menu.cpp, before the music): the screen's line started, cut or left as it is.
  void VoiceFrame() {
    std::string key, tag;
    fs::path file;
    if (open_ && page_ == Page::kLanguage && lang_voice_card_ >= 0) {
      const char* code = lang::Code(lang::Lang(lang_voice_card_));
      tag = std::string(code) + "/language_selection";
      key = tag + "#" + std::to_string(lang_voice_n_);
      file = VoiceDir() / code / "language_selection.mp3";
    } else if (const std::string line = open_ ? VoiceLineOfScreen() : ""; !line.empty()) {
      std::string code = lang::Code(lang::Current());
      std::error_code ec;
      if (!fs::exists(VoiceDir() / code / (line + ".mp3"), ec)) code = "en";  // a language without the line: English
      tag = code + "/" + line;
      key = tag;
      file = VoiceDir() / code / (line + ".mp3");
    }
    if (page_ != Page::kLanguage) lang_voice_card_ = -1, lang_hover_card_ = -1;
    const float gain = VoiceGain();
    if (key != vo_key_) {
      const bool had = !vo_key_.empty();
      vo_key_ = key, vo_held_ = false, vo_gain_ = gain;
      if (key.empty()) {
        if (had) voiceover::Stop("its screen was left");
      } else {
        std::error_code ec;
        if (gain <= 0 && !VoiceSilentTest()) {
          // Muted (master or voice-over volume 0): no line is read, and the music is never lowered for it.
          REXLOG_INFO("BF voice: {} not played (the voice-over is off, or its volume or the master volume is 0)", tag);
          voiceover::Stop("muted");
        } else if (fs::exists(file, ec)) {
          REXLOG_INFO("BF voice: the screen asks for {} (page {}, step {})", tag, int(page_), SetupStep());
          voiceover::Play(file, tag, gain, VoiceSilentTest());
        } else {
          REXLOG_WARN("BF voice: no line {} ({})", tag, file.string());
          voiceover::Stop("a screen without a line");
        }
      }
    }
    // The game files page's video tutorial plays with its own sound: the line stops for it (TekRantGaming's rule:
    // never two voices at once) and stays stopped on that page.
    if (!vo_key_.empty() && !vo_held_ && tutorial_open_ && news::VideoPlaying()) {
      vo_held_ = true;
      voiceover::Stop("the video tutorial plays");
    }
    if (gain != vo_gain_) {
      const bool was_off = vo_gain_ <= 0;
      vo_gain_ = gain;
      if (gain <= 0 && !VoiceSilentTest()) voiceover::Stop("turned off or muted");  // at once, the music back with it
      else if (was_off && !vo_key_.empty()) vo_key_.clear();  // on again: the screen's line from its start next frame
      else voiceover::SetGain(gain);
    }
  }

  // ---- the VOICE-OVER chip (the user, 12 Dec 2026): at the top right of every page that speaks (the language page,
  // the first start's steps, Two ways to play), a click turns the narrator off or on. The click is the chip's alone:
  // taken before the page is drawn (VoiceOverChipClick), the chip drawn over it after (VoiceOverChip).
  bool VoiceOverOn() { return Cvar("bf_voiceover") != "false"; }
  bool VoiceOverChipShown() {
    if (!open_ || bf1943::EditorApp()) return false;
    return page_ == Page::kLanguage || page_ == Page::kBriefing || !VoiceLineOfScreen().empty();
  }
  void VoiceOverChipRect(const Stage& st, ImVec2& a, ImVec2& b) {
    const kit::Fonts& f = kit::GetFonts();
    const std::string label = VoiceOverOn() ? TR("VOICE-OVER: ON") : TR("VOICE-OVER: OFF");
    const float w = kit::SpacedWidth(f.typed, st(10), label, st(1.5f)) + st(24);
    b = st.P(1240, 82), a = ImVec2(b.x - w, b.y - st(24));
  }
  bool VoiceOverChipClick(ImGuiIO& io) {
    if (!VoiceOverChipShown() || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return false;
    ImVec2 a, b;
    VoiceOverChipRect(StageOf(io), a, b);
    if (!ImGui::IsMouseHoveringRect(a, b)) return false;
    io.MouseDown[0] = false;  // the page under it never sees this click (put back after the page, game_menu.cpp)
    const bool on = !VoiceOverOn();
    SetCvar("bf_voiceover", on ? "true" : "false");
    settings_.Save();
    REXLOG_INFO("BF voice: the voice-over turned {} (the chip)", on ? "on" : "off");
    // Two ways to play's narration follows at once: from where it is, by the clock when off (BriefingPlayFrom).
    if (page_ == Page::kBriefing && briefing_started_) BriefingPlayFrom(briefing_t_);
    return true;
  }
  void VoiceOverChip(ImDrawList* d, ImGuiIO& io) {
    if (!VoiceOverChipShown()) return;
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    ImVec2 a, b;
    VoiceOverChipRect(st, a, b);
    const bool on = VoiceOverOn(), hover = ImGui::IsMouseHoveringRect(a, b);
    d->AddRectFilled(a, b, hover ? IM_COL32(40, 44, 32, 235) : IM_COL32(13, 15, 11, 204));
    d->AddRect(a, b, on ? IM_COL32(241, 234, 211, 60) : kit::kStamp, 0, 0, 1.0f);
    kit::Spaced(d, f.typed, st(10), ImVec2(a.x + st(12), a.y + st(6.5f)), on ? kit::kCream : kit::kKhakiDim,
                on ? TR("VOICE-OVER: ON") : TR("VOICE-OVER: OFF"), st(1.5f));
  }

  // The menu music's gain under a voice (the onboarding's lines, the briefing's narration): 1, or kMusicDuckDb,
  // faded in decibels so the change is smooth and never clicks.
  float MusicDuck(bool voice) {
    const double now = MenuTime();
    const float target = voice ? kMusicDuckDb : 0.0f;
    if (target != music_duck_target_db_) {
      music_duck_target_db_ = target, music_duck_logged_ = false;
      REXLOG_INFO("BF voice: the music {} (from {:.1f} dB)", voice ? "ducks under the voice" : "comes back", music_duck_db_);
    }
    const double dt = music_duck_at_ < 0 ? 0.0 : std::clamp(now - music_duck_at_, 0.0, 0.1);
    music_duck_at_ = now;
    if (music_duck_db_ > target) music_duck_db_ = std::max(target, music_duck_db_ + float(dt / kDuckDown) * kMusicDuckDb);
    else if (music_duck_db_ < target) music_duck_db_ = std::min(target, music_duck_db_ - float(dt / kDuckUp) * kMusicDuckDb);
    const float gain = music_duck_db_ >= 0 ? 1.0f : music_duck_db_ <= kMusicDuckDb ? 0.0f : std::pow(10.0f, music_duck_db_ / 20.0f);
    if (!music_duck_logged_ && music_duck_db_ == target) {
      music_duck_logged_ = true;
      REXLOG_INFO("BF voice: music duck level {:.2f} ({:.0f} dB)", gain, music_duck_db_);
    }
    return gain;
  }
