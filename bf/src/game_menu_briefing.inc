// "Two ways to play" (TekRantGaming, 1 Dec 2026): a narrated page that tells Classic from Reborn Operations. Players
// kept thinking the new graphics had gone into Classic; his brief: Classic is the original game's look, with optional
// enhancements only, and the clouds, fog, time of day and storms live in Reborn Operations; every enhancement is in
// Settings and optional. The onboarding prototype he approved (artifact "Two Ways to Play", demo with his recorded
// voice-over) is drawn here as it was: the same scenes, timed to the words of data\briefing\two_ways_to_play.wav.
//
// Two places show it:
// - the first start, step 8 of 9, before Ready. Continue works once the page has been open 5 seconds
//   (kBriefingSkipAfter; TekRantGaming, 18 Dec 2026: "It's unskippable. Can we make it skippable after 5 seconds have
//   passed?"), the prompt counting down until then. Before: at any time (12 Dec 2026: "don't make any of the pages
//   timed"), and first only once the voice-over had played to its end;
// - Quick Play and Server Browser, for a player whose setup was done before this page existed: once, before the
//   server type page, with Skip ("when the user clicks server browser or quick play ... it will remember if it's been
//   played before and won't play the next time ... on that version, be a skip option").
// Heard to the end or skipped, it is remembered (settings: two_ways_heard = 1) and never shown again by itself.
//
// Every scene's state (what shows, fades, the same-spot slider, the settings rows) is worked out from the voice-over's
// second alone (BriefingAt), so a replay, a chapter heard again or a test jump draw it as it was the first time. The
// times are the recording's own: each line and each named item starts on its words (the prototype's alignment of the
// recording against the script). Included inside GameMenu (game_menu.cpp) after game_menu_setup.inc.

  // ---- the recording and its lines
  static constexpr float kBriefLength = 82.8f;  // the recording's length: the times below are its seconds
  enum BriefBeat { kBriefTwo, kBriefClassic, kBriefReborn, kBriefRule, kBriefControl, kBriefEnd, kBriefBeats };
  struct BriefCue {
    float t;
    int beat;
    const char* line;  // the caption: the line as it is spoken (English: the recording's own words)
  };
  static constexpr BriefCue kBriefCues[] = {
      {0.0f, kBriefTwo, N_("Listen up, recruit. 1943 Reborn gives you two ways to play:")},
      {5.1f, kBriefTwo, N_("Classic, and Reborn Operations. Here's the difference, nice and simple.")},
      {10.0f, kBriefClassic, N_("Classic is the original game, just as it was in 2009.")},
      {13.8f, kBriefClassic, N_("Same maps, same weapons, same vehicles, same daytime sky.")},
      {18.2f, kBriefClassic, N_("Classic is always Classic. No night, no rolling fog, no rain, no storms. None of the new weather.")},
      {25.2f, kBriefClassic, N_("Not on any Classic server, and no setting can add it.")},
      {28.2f, kBriefReborn, N_("Reborn Operations is where everything new lives:")},
      {30.7f, kBriefReborn, N_("new skies with real moving clouds, rolling fog, rain and storms, and the time of day.")},
      {36.3f, kBriefReborn, N_("Right now that means night battles and dawn battles, with a storm that builds as the tickets run down.")},
      {41.6f, kBriefReborn, N_("And when we add something new, this is where it goes.")},
      {44.4f, kBriefRule, N_("Here's an easy way to remember it.")},
      {46.2f, kBriefRule, N_("The server picks the world: the sky, the weather and the time of day.")},
      {50.2f, kBriefRule, N_("You pick the picture: how good, how sharp and how smooth it looks on your screen.")},
      {54.8f, kBriefRule, N_("The server sets the sky. You set the picture.")},
      {57.8f, kBriefControl, N_("Your picture settings work in both modes: better shadows, better lighting, a higher resolution and a higher frame rate.")},
      {64.6f, kBriefControl, N_("They make the game look better, but they never change the world. Classic stays Classic.")},
      {69.5f, kBriefControl, N_("You'll find them all in Settings, and every one of them can be turned down or off.")},
      {73.4f, kBriefEnd, N_("So remember: want the original? Pick Classic. Want the new stuff? Pick Reborn Operations.")},
      {79.4f, kBriefEnd, N_("Have a blast, soldier. See you on the islands.")},
  };
  static constexpr const char* kBriefChapters[kBriefBeats] = {N_("TWO WAYS"),   N_("CLASSIC"),  N_("REBORN OPS"),
                                                              N_("THE RULE"),   N_("SETTINGS"), N_("GO")};
  // The settings scene's rows, in the order the voice names them (shadows, lighting, resolution, frame rate): the tab
  // and row as Settings has them, an example value (the High preset in Fullscreen at 1080p, 60), and a lower value
  // the row really has ("every one of them can be turned down or off").
  struct BriefRow {
    const char* tab;
    const char* name;
    const char* from;
    const char* to;
  };
  static constexpr BriefRow kBriefRows[] = {
      {N_("GRAPHICS"), N_("Shadow quality"), N_("High (2x)"), N_("Original")},
      {N_("GRAPHICS"), N_("Soft shadows"), N_("Soft"), N_("Off")},
      {N_("GRAPHICS"), N_("Ambient occlusion"), N_("On"), N_("Off")},
      {N_("GRAPHICS"), N_("Global illumination"), N_("On"), N_("Off")},
      {N_("DISPLAY"), N_("Resolution"), "1920 \xC3\x97 1080", "1280 \xC3\x97 720"},
      {N_("DISPLAY"), N_("Frame rate"), "60", N_("30 (Xbox 360)")},
  };
  static constexpr float kBriefRowNamed[] = {60.1f, 60.6f, 61.2f, 61.6f, 62.0f, 63.3f};  // each named ("better shadows"...)
  static constexpr float kBriefRowsNamedEnd = 64.4f;
  static constexpr float kBriefRowLowered = 71.2f, kBriefRowLowerStep = 0.3f, kBriefRowsLoweredEnd = 73.2f;  // "turned down or off"

  // ---- the page's state
  bool briefing_setup_ = true;     // the first start's step (no Skip), or Quick Play's and Server Browser's (Skip)
  bool briefing_quick_ = false;    // from Quick Play (else Server Browser): where it goes on to
  bool briefing_started_ = false;  // the voice (or the clock) runs from briefing_from_
  bool briefing_done_ = false;     // heard to the end once (Continue works before it too)
  double briefing_opened_at_ = 0;  // FamilyClock() when the page came up (the first start's 5 seconds before Continue)
  int briefing_drawn_frame_ = -10;  // the last frame the page was drawn (a gap: it came up again)
  bool briefing_wait_over_ = false; // the 5 seconds passed once since OpenBriefing (Back from Ready does not wait again)
  double briefing_wait_said_ = -100;
  static constexpr double kBriefingSkipAfter = 5.0;
  bool briefing_sound_ = false;    // the voice-over plays (else the clock keeps its time)
  double briefing_from_ = 0;       // where the voice (or the clock) started, seconds into the recording
  double briefing_clock_at_ = 0;   // FamilyClock() when the clock started
  double briefing_t_ = 0, briefing_max_ = 0;  // now, and the furthest heard
  int briefing_cue_ = -1;          // the line shown (logged when it changes)
  bool briefing_wipe_held_ = false;  // the player moved the same-spot slider (this beat)
  float briefing_wipe_ = 100;       // where they left it: 0 all Reborn Operations, 100 all Classic
  int briefing_wipe_beat_ = -1;

  fs::path BriefingDir() const { return ExecutableDir() / "data" / "briefing"; }
  fs::path BriefingWav() const { return BriefingDir() / "two_ways_to_play.wav"; }
  double BriefingLength() {
    static double length = 0;
    if (length <= 0) length = briefing_audio::Length(BriefingWav());
    return length > 1 ? length : double(kBriefLength);
  }
  float BriefScale() { return float(BriefingLength() / double(kBriefLength)); }  // a re-recorded file: the beats follow it
  bool BriefingHeard() { return settings_.Get("two_ways_heard", "") == "1"; }
  // Before Quick Play and Server Browser: always for players. Test runs that walk the menus by script (BF_DEV_SCRIPTED)
  // go straight on unless they test this page (BF_DEV_BRIEFING=1).
  static bool BriefingOnEntry() {
#if defined(BF_DEV_TOOLS)
    const char* scripted = std::getenv("BF_DEV_SCRIPTED");
    const char* want = std::getenv("BF_DEV_BRIEFING");
    if (scripted && *scripted == '1' && !(want && *want == '1')) return false;
#endif
    return true;
  }

  // Opens the page: `setup` the first start's step, else before Quick Play's (quick) or Server Browser's server type page.
  void OpenBriefing(bool setup, bool quick) {
    page_ = Page::kBriefing, briefing_setup_ = setup, briefing_quick_ = quick;
    briefing_done_ = false, briefing_max_ = 0;
    briefing_wait_over_ = false;
    double from = 0;
#if defined(BF_DEV_TOOLS)
    // BF_DEV_BRIEFING_FROM=<seconds> (tests): opened as if heard that far (a scene's screenshot without the wait).
    if (const char* v = std::getenv("BF_DEV_BRIEFING_FROM"); v && *v) from = std::atof(v), briefing_max_ = from;
#endif
    BriefingPlayFrom(from);
    REXLOG_INFO("BF briefing: opened ({}), {:.1f} s", setup ? "the first start's step 8" : quick ? "before Quick Play" : "before the Server Browser",
                BriefingLength());
  }
  // Master volume x Voice-over volume, as the first start's other lines (game_menu_voiceover.inc VoiceGain).
  float BriefingGain() { return VoiceGain(); }
  double BriefingSpeed() const {
#if defined(BF_DEV_TOOLS)
    // BF_DEV_BRIEFING_SPEED=<x> (tests): the clock runs x times as fast (the voice is not played then).
    if (const char* v = std::getenv("BF_DEV_BRIEFING_SPEED"); v && *v) return std::clamp(std::atof(v), 0.1, 100.0);
#endif
    return 1.0;
  }
  // The voice-over from `from` seconds; without sound (no device, the master volume at 0, a test's speed) the clock
  // keeps the same time, so the page is never held up by the sound.
  void BriefingPlayFrom(double from) {
    from = std::clamp(from, 0.0, BriefingLength());
    briefing_from_ = from, briefing_t_ = from, briefing_started_ = true, briefing_cue_ = -1;
    voiceover::Stop("Two ways to play speaks");  // one voice at a time (game_menu_voiceover.inc)
    briefing_clock_at_ = FamilyClock();
    float gain = BriefingGain();
    bool silent = false;
#if defined(BF_DEV_TOOLS)
    // BF_DEV_BRIEFING_SILENT=1 (tests, the PC kept silent): the voice's stream plays at gain 0, so the page follows a
    // real stream's position as a player's does.
    if (const char* v = std::getenv("BF_DEV_BRIEFING_SILENT"); v && *v == '1') silent = true, gain = 0;
#endif
    briefing_sound_ = (gain > 0 || silent) && BriefingSpeed() == 1.0 && briefing_audio::Play(BriefingWav(), from, gain);
    if (!briefing_sound_) {
      briefing_audio::Stop();
      REXLOG_INFO("BF briefing: from {:.1f} s by the clock ({})", from,
                  gain <= 0 ? "the master volume is 0" : BriefingSpeed() != 1.0 ? "a test's speed" : "no sound");
    }
  }
  void BriefingStop() {
    briefing_audio::Stop();
    briefing_started_ = false, briefing_sound_ = false;
  }
  double BriefingNow() {
    const double length = BriefingLength();
    if (briefing_sound_) {
      const double p = briefing_audio::Position();
      if (p >= 0) return std::min(p, length);
      briefing_sound_ = false;  // the stream went away (its device): the clock goes on from here
      briefing_from_ = briefing_t_, briefing_clock_at_ = FamilyClock();
    }
    return std::min(length, briefing_from_ + (FamilyClock() - briefing_clock_at_) * BriefingSpeed());
  }
  // Heard (or skipped): remembered, and on to Ready or to the server type page.
  void BriefingFinish(const char* how) {
    BriefingStop();
    settings_.values["two_ways_heard"] = "1";
    settings_.Save();
    REXLOG_INFO("BF briefing: {} ({})", how, briefing_setup_ ? "on to Ready" : briefing_quick_ ? "on to Quick Play" : "on to the Server Browser");
    if (FirstBack()) return;  // ours
    if (briefing_setup_) {
      SetupNext();
      return;
    }
    OpenModes(briefing_quick_);
  }

  // ---- drawing helpers
  static ImU32 BriefAlpha(ImU32 c, float a) {
    const unsigned ca = (c >> IM_COL32_A_SHIFT) & 0xFF;
    return (c & ~IM_COL32_A_MASK) | (ImU32(float(ca) * std::clamp(a, 0.0f, 1.0f) + 0.5f) << IM_COL32_A_SHIFT);
  }
  static float BriefEase(float k) {
    k = std::clamp(k, 0.0f, 1.0f);
    return k < 0.5f ? 2 * k * k : 1 - (-2 * k + 2) * (-2 * k + 2) * 0.5f;
  }
  static float BriefIn(double t, float at) { return std::clamp(float(t - at) / 0.35f, 0.0f, 1.0f); }  // an item's fade in
  static void BriefTick(ImDrawList* d, ImVec2 at, float s, ImU32 col) {  // a check mark, `s` high, its top left at `at`
    const ImVec2 pts[3] = {ImVec2(at.x, at.y + s * 0.55f), ImVec2(at.x + s * 0.35f, at.y + s * 0.9f), ImVec2(at.x + s, at.y + s * 0.1f)};
    d->AddPolyline(pts, 3, col, 0, s * 0.18f);
  }
  static void BriefCross(ImDrawList* d, ImVec2 at, float s, ImU32 col) {
    d->AddLine(at, ImVec2(at.x + s, at.y + s), col, s * 0.18f);
    d->AddLine(ImVec2(at.x + s, at.y), ImVec2(at.x, at.y + s), col, s * 0.18f);
  }
  // A dark label on a picture's corner (CLASSIC, REBORN OPERATIONS...), right aligned when `right`.
  void BriefTag(ImDrawList* d, const Stage& st, ImVec2 at, const std::string& t, float a, bool right = false) {
    const kit::Fonts& f = kit::GetFonts();
    const float size = st(9), track = st(1.8f), w = kit::SpacedWidth(f.typed, size, t, track) + st(16), h = st(22);
    const ImVec2 p0(right ? at.x - w : at.x, at.y);
    d->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), BriefAlpha(IM_COL32(13, 15, 11, 205), a));
    kit::Spaced(d, f.typed, size, ImVec2(p0.x + st(8), p0.y + st(6)), BriefAlpha(kit::kCream, a), t, track);
  }
  // A picture of data\briefing or data\modes filling a..b (cropped to the box's shape).
  void BriefPicture(ImDrawList* d, const fs::path& file, ImVec2 a, ImVec2 b, float alpha, int max_width = 0) {
    if (!kit::DrawImageFile(d, file, a, b, false, false, max_width, IM_COL32(255, 255, 255, int(255 * std::clamp(alpha, 0.0f, 1.0f)))))
      d->AddRectFilled(a, b, BriefAlpha(IM_COL32(34, 36, 27, 255), alpha));
  }
  // The red stamp, turned a little (the ORIGINAL on Classic's picture).
  void BriefStamp(ImDrawList* d, const Stage& st, ImVec2 centre, const std::string& top, const std::string& under, float a) {
    const kit::Fonts& f = kit::GetFonts();
    const float big = st(21), sm = st(8.5f);
    const float w = std::max(kit::SpacedWidth(f.typed, big, top, st(3)), kit::SpacedWidth(f.typed, sm, under, st(2.6f))) + st(24);
    const float h = st(46);
    const ImVec2 p0(centre.x - w * 0.5f, centre.y - h * 0.5f), p1(centre.x + w * 0.5f, centre.y + h * 0.5f);
    kit::Turn turn(d, centre, -6);
    d->AddRectFilled(p0, p1, BriefAlpha(IM_COL32(236, 229, 209, 220), a));
    d->AddRect(p0, p1, BriefAlpha(kit::kStamp, a), 0, 0, st(3));
    const float tw = kit::SpacedWidth(f.typed, big, top, st(3)), sw = kit::SpacedWidth(f.typed, sm, under, st(2.6f));
    kit::Spaced(d, f.typed, big, ImVec2(centre.x - tw * 0.5f, p0.y + st(6)), BriefAlpha(kit::kStamp, a), top, st(3));
    kit::Spaced(d, f.typed, sm, ImVec2(centre.x - sw * 0.5f, p0.y + st(31)), BriefAlpha(kit::kStamp, a), under, st(2.6f));
  }

  // The same-spot slider's place (0 all Reborn Operations .. 100 all Classic) and which Reborn picture shows
  // (0 night, 1 dawn, 2 storm), from the second alone: each move eases over 1.4 s from where the last one ended.
  static void BriefWipeAt(double t, float k, float& pos, int& show) {
    struct Key {
      float t, to;
      int show;
    };
    static constexpr Key kKeys[] = {{28.6f, 50, 0},   // "Reborn Operations is where everything new lives"
                                    {31.3f, 40, 2},   // "real moving clouds, rolling fog, rain and storms"
                                    {37.2f, 30, 0},   // "night battles"
                                    {38.2f, 30, 1},   // "dawn battles"
                                    {39.3f, 35, 2}};  // "a storm that builds as the tickets run down"
    float from = 100;
    pos = 100, show = 0;
    for (const Key& key : kKeys) {
      if (t < key.t * k) break;
      pos = from + (key.to - from) * BriefEase(float(t - key.t * k) / 1.4f);
      show = key.show, from = key.to;
    }
  }

  // ---- the scenes (x, y in the scene area's stage units: 753 x 356 from `o`)
  void BriefSceneTwo(ImDrawList* d, const Stage& st, ImVec2 o, float a) {
    const kit::Fonts& f = kit::GetFonts();
    auto card = [&](float x, const char* eyebrow, const std::string& text, const char* pic1, const char* pic2, const std::string& title) {
      const ImVec2 c0(o.x + st(x), o.y + st(4)), c1(c0.x + st(352), c0.y + st(348));
      d->AddRectFilled(c0, c1, BriefAlpha(kit::kPaperCard, a));
      d->AddRect(c0, c1, BriefAlpha(kit::kBorder, a), 0, 0, 1.0f);
      const ImVec2 q0(c0.x + st(10), c0.y + st(10)), q1(c1.x - st(10), c0.y + st(220));
      const fs::path modes = ExecutableDir() / "data" / "modes";
      if (*pic2) {
        const float mid = (q0.x + q1.x) * 0.5f;
        BriefPicture(d, modes / (std::string(pic1) + ".jpg"), q0, ImVec2(mid, q1.y), a, 800);
        BriefPicture(d, modes / (std::string(pic2) + ".jpg"), ImVec2(mid, q0.y), q1, a, 800);
      } else {
        BriefPicture(d, modes / (std::string(pic1) + ".jpg"), q0, q1, a, 800);
      }
      const float cap = st(22), tw = kit::GameTextWidth(kit::GameFont::kHeadline, cap, title);
      const float fit = std::min(1.0f, (q1.x - q0.x - st(28)) / std::max(1.0f, tw));
      kit::GameText(d, kit::GameFont::kHeadline, cap * fit, ImVec2(q0.x + st(15), q1.y - st(14) - cap * fit + st(1.5f)), BriefAlpha(IM_COL32(0, 0, 0, 150), a), title);
      kit::GameText(d, kit::GameFont::kHeadline, cap * fit, ImVec2(q0.x + st(14), q1.y - st(14) - cap * fit), BriefAlpha(kit::kCream, a), title);
      kit::Spaced(d, f.typed, st(9.5f), ImVec2(c0.x + st(14), c0.y + st(232)), BriefAlpha(kit::kInkSection, a), eyebrow, st(2));
      kit::Wrapped(d, f.ui, st(15), ImVec2(c0.x + st(14), c0.y + st(250)), BriefAlpha(kit::kInk, a), text, st(324));
    };
    // The server type page's own cards' words (TekRantGaming's, game_menu_modes.inc).
    card(0, TR("THE ORIGINAL \xC2\xB7 2009"), std::string(TR("The original game, as it was in 2009.")) + " " + TR("Join the battlefield just as you remember it."),
         "classic", "", TR("CLASSIC"));
    card(400, TR("NIGHT OPS \xC2\xB7 DAYBREAK"),
         std::string(TR("The Reborn experience: advanced new graphics,")) + " " + TR("weather systems and storms, time of day changes") + " " +
             TR("and much more, in Night Ops and Daybreak rounds."),
         "reborn_night", "daybreak", TR("REBORN OPERATIONS"));
    const ImVec2 c(o.x + st(376), o.y + st(178));
    d->AddCircleFilled(c, st(24), BriefAlpha(kit::kPaper, a), 32);
    d->AddCircleFilled(c, st(21), BriefAlpha(kit::kInk, a), 32);
    const std::string orw = TR("OR");
    const float ow = kit::SpacedWidth(f.typed, st(14), orw, st(1));
    kit::Spaced(d, f.typed, st(14), ImVec2(c.x - ow * 0.5f, c.y - st(9)), BriefAlpha(kit::kCream, a), orw, st(1));
  }

  void BriefSceneClassic(ImDrawList* d, const Stage& st, ImVec2 o, float a, double t, float k) {
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 q0(o.x, o.y + st(4)), q1(o.x + st(456), o.y + st(260));
    BriefPicture(d, BriefingDir() / "spot_classic.jpg", q0, q1, a);
    d->AddRect(q0, q1, BriefAlpha(kit::kBorder, a), 0, 0, 1.0f);
    BriefTag(d, st, q0, TR("CLASSIC"), a);
    if (float s = BriefIn(t, 10.0f * k); s > 0)
      BriefStamp(d, st, ImVec2(o.x + st(380), o.y + st(229) + st(6) * (1 - s)), TR("ORIGINAL"), "2009", a * s);
    kit::Spaced(d, f.typed, st(8.5f), ImVec2(o.x, o.y + st(270)), BriefAlpha(kit::kInkSection, a), TR("GUADALCANAL \xC2\xB7 A CLASSIC SERVER"), st(1.6f));
    // What Classic has, and what it never has, each as it is said.
    const float x = o.x + st(474), w = st(279);
    float y = o.y + st(4);
    auto header = [&](const std::string& t2, float at, ImU32 col) {
      const float s = BriefIn(t, at * k);
      if (s > 0) kit::Spaced(d, f.typed, st(10), ImVec2(x, y + st(6) * (1 - s)), BriefAlpha(col, a * s), t2, st(2));
      y += st(20);
    };
    auto item = [&](const std::string& t2, float at, bool yes) {
      const float s = BriefIn(t, at * k), dy = st(6) * (1 - s);
      if (s > 0) {
        const ImU32 mark = BriefAlpha(yes ? kit::kGreen : kit::kStamp, a * s);
        if (yes) BriefTick(d, ImVec2(x, y + st(4) + dy), st(12), mark);
        else BriefCross(d, ImVec2(x + st(1), y + st(5) + dy), st(10), mark);
        const ImU32 ink = BriefAlpha(yes ? kit::kInk : kit::kInkFaint, a * s);
        kit::AddText(d, f.ui, st(15.5f), ImVec2(x + st(25), y + dy), ink, t2.c_str());
        if (!yes) {
          const float tw = kit::TextWidth(f.ui, st(15.5f), t2);
          d->AddLine(ImVec2(x + st(24), y + st(9.5f) + dy), ImVec2(x + st(26) + tw, y + st(9.5f) + dy), BriefAlpha(IM_COL32(206, 62, 48, 190), a * s), st(2));
        }
      }
      y += st(24);
    };
    header(TR("ON CLASSIC"), 13.8f, kit::kInkSection);
    item(TR("The original maps"), 13.8f, true);
    item(TR("The original weapons"), 14.7f, true);
    item(TR("The original vehicles"), 15.6f, true);
    item(TR("The original daytime sky"), 16.7f, true);
    y += st(10);
    header(TR("NOT ON CLASSIC"), 20.2f, kit::kStamp);
    item(TR("Night"), 20.2f, false);
    item(TR("Rolling fog"), 20.9f, false);
    item(TR("Rain"), 22.1f, false);
    item(TR("Storms"), 22.6f, false);
    item(TR("Any of the new weather"), 23.9f, false);
    if (float s = BriefIn(t, 25.2f * k); s > 0) {  // the lock
      y += st(8) + st(6) * (1 - s);
      const std::string l1 = TR("NOT ON ANY CLASSIC SERVER."), l2 = TR("NO SETTING CAN ADD THEM.");
      const ImVec2 b0(x, y), b1(x + w, y + st(44));
      d->AddRectFilled(b0, b1, BriefAlpha(kit::kInk, a * s));
      const ImVec2 lk(b0.x + st(12), b0.y + st(13));  // a padlock
      d->AddRectFilled(ImVec2(lk.x, lk.y + st(8)), ImVec2(lk.x + st(13), lk.y + st(18)), BriefAlpha(kit::kCream, a * s));
      d->PathArcTo(ImVec2(lk.x + st(6.5f), lk.y + st(7)), st(4.5f), 3.14159f, 2 * 3.14159f, 12);
      d->PathStroke(BriefAlpha(kit::kCream, a * s), 0, st(2));
      kit::Spaced(d, f.typed, st(9.5f), ImVec2(b0.x + st(34), b0.y + st(9)), BriefAlpha(kit::kCream, a * s), l1, st(1.3f));
      kit::Spaced(d, f.typed, st(9.5f), ImVec2(b0.x + st(34), b0.y + st(24)), BriefAlpha(kit::kCream, a * s), l2, st(1.3f));
    }
  }

  void BriefSceneReborn(ImDrawList* d, ImGuiIO& io, const Stage& st, ImVec2 o, float a, double t, float k, Input& in, bool live) {
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 q0(o.x, o.y + st(4)), q1(o.x + st(753), o.y + st(276));
    float pos = 100;
    int show = 0;
    BriefWipeAt(t, k, pos, show);
    if (live) {
      // The player's own: LB and RB (Q and E), or the mouse dragged on the picture; theirs until the next scene.
      if (briefing_wipe_beat_ != kBriefReborn) briefing_wipe_held_ = false, briefing_wipe_beat_ = kBriefReborn;
      if (in.prev_tab || in.next_tab) {
        if (!briefing_wipe_held_) briefing_wipe_ = pos;
        briefing_wipe_held_ = true;
        briefing_wipe_ = std::clamp(briefing_wipe_ + (in.prev_tab ? -10.0f : 10.0f), 0.0f, 100.0f);
      }
      if (ImGui::IsMouseHoveringRect(q0, q1) && io.MouseDown[0]) {
        briefing_wipe_held_ = true;
        briefing_wipe_ = std::clamp((io.MousePos.x - q0.x) / (q1.x - q0.x) * 100.0f, 0.0f, 100.0f);
      }
      if (briefing_wipe_held_) pos = briefing_wipe_;
    }
    static constexpr const char* kShow[3] = {"spot_night.jpg", "spot_dawn.jpg", "spot_storm.jpg"};
    BriefPicture(d, BriefingDir() / "spot_classic.jpg", q0, q1, a);
    {  // the Reborn Operations picture over its right part, from the slider to the edge
      const fs::path over = BriefingDir() / kShow[show];
      ImVec2 uv0, uv1;
      int pw = 0, ph = 0;
      kit::DrawImageFile(d, over, ImVec2(0, 0), ImVec2(0, 0));  // decoded and in the atlas (nothing drawn: no area)
      if (kit::ImageFileUv(over, uv0, uv1, pw, ph) && pw > 0 && ph > 0) {
        const float box = (q1.x - q0.x) / (q1.y - q0.y), pic = float(pw) / float(ph);
        if (pic > box) {
          const float du = (uv1.x - uv0.x) * (1 - box / pic) * 0.5f;
          uv0.x += du, uv1.x -= du;
        } else {
          const float dv = (uv1.y - uv0.y) * (1 - pic / box) * 0.5f;
          uv0.y += dv, uv1.y -= dv;
        }
        const float fr = pos / 100.0f, x = q0.x + (q1.x - q0.x) * fr;
        if (x < q1.x)
          d->AddImage(ImGui::GetIO().Fonts->TexRef, ImVec2(x, q0.y), q1, ImVec2(uv0.x + (uv1.x - uv0.x) * fr, uv0.y), uv1,
                      IM_COL32(255, 255, 255, int(255 * a)));
      }
    }
    d->AddRect(q0, q1, BriefAlpha(kit::kBorder, a), 0, 0, 1.0f);
    const float hx = q0.x + (q1.x - q0.x) * pos / 100.0f;
    d->AddRectFilled(ImVec2(hx - st(1), q0.y), ImVec2(hx + st(1), q1.y), BriefAlpha(kit::kCream, a));
    const ImVec2 kc(hx, (q0.y + q1.y) * 0.5f);
    d->AddCircleFilled(kc, st(17), BriefAlpha(kit::kCream, a), 32);
    d->AddCircleFilled(kc, st(15), BriefAlpha(kit::kInk, a), 32);
    d->AddTriangleFilled(ImVec2(kc.x - st(10), kc.y), ImVec2(kc.x - st(3), kc.y - st(5)), ImVec2(kc.x - st(3), kc.y + st(5)), BriefAlpha(kit::kCream, a));
    d->AddTriangleFilled(ImVec2(kc.x + st(10), kc.y), ImVec2(kc.x + st(3), kc.y - st(5)), ImVec2(kc.x + st(3), kc.y + st(5)), BriefAlpha(kit::kCream, a));
    BriefTag(d, st, q0, TR("CLASSIC"), a);
    const char* kLabel[3] = {N_("REBORN OPERATIONS \xC2\xB7 NIGHT OPS ROUND"), N_("REBORN OPERATIONS \xC2\xB7 DAYBREAK ROUND"),
                             N_("REBORN OPERATIONS \xC2\xB7 STORM")};
    BriefTag(d, st, ImVec2(q1.x, q0.y), TR(kLabel[show]), a, true);
    {
      const std::string same = TR("SAME SPOT");
      const float sw = kit::SpacedWidth(f.typed, st(8.5f), same, st(1.4f)) + st(16);
      const ImVec2 s0((q0.x + q1.x - sw) * 0.5f, q1.y - st(30)), s1(s0.x + sw, q1.y - st(10));
      d->AddRectFilled(s0, s1, BriefAlpha(IM_COL32(13, 15, 11, 184), a));
      kit::Spaced(d, f.typed, st(8.5f), ImVec2(s0.x + st(8), s0.y + st(5)), BriefAlpha(kit::kKhaki, a), same, st(1.4f));
    }
    // What lives there, each as it is named (the last, in green, on "this is where it goes").
    struct Tag {
      const char* text;
      float at;
      bool green;
    };
    static constexpr Tag kTags[] = {{N_("MOVING CLOUDS"), 31.4f, false}, {N_("ROLLING FOG"), 32.8f, false},
                                    {N_("RAIN AND STORMS"), 33.8f, false}, {N_("TIME OF DAY"), 35.0f, false},
                                    {N_("NIGHT BATTLES"), 37.2f, false}, {N_("DAWN BATTLES"), 38.2f, false},
                                    {N_("NEW THINGS GO HERE"), 43.1f, true}};
    float x = o.x, y = o.y + st(288);
    for (const Tag& tag : kTags) {
      const std::string text = TR(tag.text);
      const float size = st(9.5f), track = st(1.5f), w = kit::SpacedWidth(f.typed, size, text, track) + st(16), h = st(22);
      if (x + w > o.x + st(753)) x = o.x, y += h + st(6);
      if (const float s = BriefIn(t, tag.at * k); s > 0) {
        const float dy = st(6) * (1 - s);
        d->AddRectFilled(ImVec2(x, y + dy), ImVec2(x + w, y + h + dy), BriefAlpha(tag.green ? kit::kGreen : kit::kInk, a * s));
        kit::Spaced(d, f.typed, size, ImVec2(x + st(8), y + st(6) + dy), BriefAlpha(kit::kCream, a * s), text, track);
      }
      x += w + st(6);
    }
  }

  void BriefSceneRule(ImDrawList* d, const Stage& st, ImVec2 o, float a, double t, float k) {
    const kit::Fonts& f = kit::GetFonts();
    // Which columns the voice is on: all dim at "Here's an easy way", the server's two at "The server picks the world",
    // the player's at "You pick the picture", all three at "The server sets the sky. You set the picture."
    const bool server = t >= 46.2 * k && (t < 50.2 * k || t >= 54.8 * k), you = t >= 50.2 * k;
    auto bracket = [&](float x, float w, const std::string& text, float at, float cap) {
      const float s = BriefIn(t, at * k);
      if (s <= 0) return;
      const float dy = st(6) * (1 - s), tw = kit::GameTextWidth(kit::GameFont::kHeadline, cap, text);
      const float fit = std::min(1.0f, st(w) / std::max(1.0f, tw));
      kit::GameText(d, kit::GameFont::kHeadline, cap * fit, ImVec2(o.x + st(x), o.y + st(26) - cap * fit + dy), BriefAlpha(kit::kInk, a * s), text);
      const ImU32 c = BriefAlpha(kit::kInk, a * s);
      const float y0 = o.y + st(32) + dy, y1 = y0 + st(8);
      d->AddLine(ImVec2(o.x + st(x), y1), ImVec2(o.x + st(x), y0), c, st(2));
      d->AddLine(ImVec2(o.x + st(x), y0), ImVec2(o.x + st(x + w), y0), c, st(2));
      d->AddLine(ImVec2(o.x + st(x + w), y0), ImVec2(o.x + st(x + w), y1), c, st(2));
    };
    bracket(0, 494, TR("THE SERVER SETS THE SKY"), 46.2f, st(22));
    bracket(508, 245, TR("YOU SET THE PICTURE"), 50.2f, st(16));
    struct Line {
      std::string text, path;
    };
    auto column = [&](float x, float w, bool lit, bool mine, const std::string& eyebrow, const std::string& title, const std::vector<Line>& lines,
                      ImU32 dot, const std::string& note) {
      const float ca = a * (lit ? 1.0f : 0.35f);
      const ImVec2 c0(o.x + st(x), o.y + st(54)), c1(c0.x + st(w), o.y + st(356));
      d->AddRectFilled(c0, c1, BriefAlpha(mine ? kit::kPaperLight : kit::kPaperCard, ca));
      d->AddRect(c0, c1, BriefAlpha(mine ? kit::kGreen : kit::kBorder, ca), 0, 0, mine ? st(2) : 1.0f);
      float y = c0.y + st(10);
      kit::Spaced(d, f.typed, st(9), ImVec2(c0.x + st(12), y), BriefAlpha(kit::kInkSection, ca), eyebrow, st(1.8f));
      y += st(15);
      y += kit::Wrapped(d, f.ui_bold, st(18), ImVec2(c0.x + st(12), y), BriefAlpha(kit::kInk, ca), title, st(w - 24)) + st(6);
      for (const Line& l : lines) {
        d->AddRectFilled(ImVec2(c0.x + st(12), y + st(7)), ImVec2(c0.x + st(18), y + st(13)), BriefAlpha(dot, ca));
        y += kit::Wrapped(d, f.ui, st(14), ImVec2(c0.x + st(26), y), BriefAlpha(kit::kInk, ca), l.text, st(w - 38));
        if (!l.path.empty()) y += kit::Wrapped(d, f.typed, st(8), ImVec2(c0.x + st(26), y + st(1)), BriefAlpha(kit::kInkFaint, ca), l.path, st(w - 38)) + st(2);
        y += st(6);
      }
      if (!note.empty()) kit::Wrapped(d, f.typed, st(9), ImVec2(c0.x + st(12), y + st(6)), BriefAlpha(kit::kStamp, ca), note, st(w - 24));
    };
    column(0, 240, server, false, TR("CLASSIC"), TR("The original world"),
           {{TR("The original daytime sky"), ""}, {TR("No new weather"), ""}}, kit::kInkFaint, TR("ALWAYS THE SAME, ON EVERY CLASSIC SERVER."));
    column(254, 240, server, false, TR("REBORN OPERATIONS"), TR("The new world"),
           {{TR("Time of day"), ""}, {TR("Moving clouds"), ""}, {TR("Rolling fog, rain and storms"), ""}, {TR("New things, as they come"), ""}},
           IM_COL32(61, 90, 138, 255), "");
    // The rows' places as Settings names them (its tabs and rows).
    column(508, 245, you, true, TR("BOTH MODES \xC2\xB7 ALL OPTIONAL"), TR("Your picture"),
           {{TR("Shadows"), Upper(TR("GRAPHICS")) + " \xE2\x80\xBA " + Upper(TR("Shadow quality")) + "\n" + Upper(TR("GRAPHICS")) + " \xE2\x80\xBA " +
                                Upper(TR("Soft shadows"))},
            {TR("Lighting"), Upper(TR("GRAPHICS")) + " \xE2\x80\xBA " + Upper(TR("Ambient occlusion")) + "\n" + Upper(TR("GRAPHICS")) +
                                 " \xE2\x80\xBA " + Upper(TR("Global illumination"))},
            {TR("Resolution"), Upper(TR("DISPLAY")) + " \xE2\x80\xBA " + Upper(TR("Window mode")) + ", " + Upper(TR("Resolution"))},
            {TR("Frame rate"), Upper(TR("DISPLAY")) + " \xE2\x80\xBA " + Upper(TR("Frame rate"))}},
           kit::kGreen, "");
  }

  void BriefSceneControl(ImDrawList* d, const Stage& st, ImVec2 o, float a, double t, float k) {
    const kit::Fonts& f = kit::GetFonts();
    const int n = int(std::size(kBriefRows));
    // The row the voice is on: each as it is named (until 64.4 s), then each as it is turned down (71.2 s on).
    int sel = -1, lowered = 0;
    for (int i = 0; i < n; ++i)
      if (t >= kBriefRowNamed[i] * k && t < kBriefRowsNamedEnd * k) sel = i;
    for (int i = 0; i < n; ++i)
      if (t >= (kBriefRowLowered + kBriefRowLowerStep * float(i)) * k) lowered = i + 1;
    if (lowered > 0 && t < kBriefRowsLoweredEnd * k) sel = lowered - 1;
    const ImVec2 b0(o.x, o.y), b1(o.x + st(488), o.y + st(356));
    d->AddRectFilled(b0, b1, BriefAlpha(IM_COL32(13, 15, 11, 235), a));
    d->AddRect(b0, b1, BriefAlpha(kit::kBorder, a), 0, 0, 1.0f);
    // The tabs as Settings has them; the one of the row the voice is on in front.
    static constexpr const char* kTabs[] = {N_("DISPLAY"), N_("GRAPHICS"), N_("AUDIO"), N_("CONTROLS"), N_("GAMEPLAY"), N_("ACCESSIBILITY"), N_("DIAGNOSTICS")};  // as Settings
    const char* front = sel >= 0 ? kBriefRows[sel].tab : "DISPLAY";
    float tx = b0.x + st(8);
    const float tsize = st(7.6f), ttrack = st(1);
    float total = 0;
    for (const char* tab : kTabs) total += kit::SpacedWidth(f.typed, tsize, TR(tab), ttrack) + st(10);
    const float squeeze = std::min(1.0f, (st(472) - st(6) * 6) / std::max(1.0f, total));
    for (const char* tab : kTabs) {
      const std::string label = TR(tab);
      const float w = (kit::SpacedWidth(f.typed, tsize * squeeze, label, ttrack) + st(10));
      const bool on = std::strcmp(tab, front) == 0;
      if (on) d->AddRectFilled(ImVec2(tx, b0.y + st(8)), ImVec2(tx + w, b0.y + st(30)), BriefAlpha(kit::kPaper, a));
      kit::Spaced(d, f.typed, tsize * squeeze, ImVec2(tx + st(5), b0.y + st(14)), BriefAlpha(on ? kit::kInk : kit::kKhakiDim, a), label, ttrack);
      tx += w + st(1);
    }
    const ImVec2 r0(b0.x + st(8), b0.y + st(30)), r1(b1.x - st(8), r0.y + st(12) + st(38) * float(n));
    d->AddRectFilled(r0, r1, BriefAlpha(kit::kPaper, a));
    for (int i = 0; i < n; ++i) {
      const BriefRow& r = kBriefRows[i];
      const ImVec2 a0(r0.x, r0.y + st(6) + st(38) * float(i)), a1(r1.x, a0.y + st(38));
      const bool on = sel == i, low = i < lowered;
      if (on) d->AddRectFilled(a0, a1, BriefAlpha(kit::kGreen, a));
      d->AddRectFilled(ImVec2(a0.x, a1.y - 1), a1, BriefAlpha(IM_COL32(34, 36, 27, 26), a));
      const ImU32 ink = BriefAlpha(on ? kit::kCream : kit::kInk, a);
      kit::Spaced(d, f.typed, st(7.5f), ImVec2(a0.x + st(12), a0.y + st(15)), BriefAlpha(on ? kit::kCream : kit::kInkSection, a), Upper(TR(r.tab)), st(1.2f));
      kit::AddText(d, f.ui, st(15), ImVec2(a0.x + st(112), a0.y + st(9)), ink, TR(r.name));
      const std::string value = TR(low ? r.to : r.from);
      const float vx0 = a1.x - st(168), vx1 = a1.x - st(12), vw = kit::TextWidth(f.ui_bold, st(14), value);
      d->AddTriangleFilled(ImVec2(vx0, a0.y + st(19)), ImVec2(vx0 + st(6), a0.y + st(15)), ImVec2(vx0 + st(6), a0.y + st(23)), BriefAlpha(on ? kit::kCream : kit::kInkFaint, a));
      d->AddTriangleFilled(ImVec2(vx1, a0.y + st(19)), ImVec2(vx1 - st(6), a0.y + st(15)), ImVec2(vx1 - st(6), a0.y + st(23)), BriefAlpha(on ? kit::kCream : kit::kInkFaint, a));
      kit::AddText(d, f.ui_bold, st(14), ImVec2((vx0 + vx1 - vw) * 0.5f, a0.y + st(10)), on ? ink : BriefAlpha(low ? kit::kGreenShadow : kit::kInk, a), value.c_str());
    }
    kit::Spaced(d, f.typed, st(8.5f), ImVec2(b0.x + st(20), r1.y + st(10)), BriefAlpha(kit::kKhaki, a),
                TR("EXAMPLE: HIGH PRESET \xC2\xB7 FULLSCREEN \xC2\xB7 1920 \xC3\x97 1080 \xC2\xB7 60"), st(1.3f));
    // Beside it: the page's heading, then what the voice says of them.
    const float sx = o.x + st(506), sw = st(247);
    {
      const std::string head = TR("YOU'RE IN CONTROL");
      const float cap = st(20), tw = kit::GameTextWidth(kit::GameFont::kHeadline, cap, head), fit = std::min(1.0f, sw / std::max(1.0f, tw));
      kit::GameText(d, kit::GameFont::kHeadline, cap * fit, ImVec2(sx, o.y + st(4)), BriefAlpha(kit::kInk, a), head);
    }
    float y = o.y + st(44);
    auto note = [&](const std::string& t2, float at) {
      const float s = BriefIn(t, at * k);
      const float h = kit::WrappedHeight(f.typed, st(9.5f), t2, sw - st(22)) + st(18);
      if (s > 0) {
        const float dy = st(6) * (1 - s);
        d->AddRectFilled(ImVec2(sx, y + dy), ImVec2(sx + sw, y + h + dy), BriefAlpha(kit::kInk, a * s));
        kit::Wrapped(d, f.typed, st(9.5f), ImVec2(sx + st(11), y + st(9) + dy), BriefAlpha(kit::kCream, a * s), t2, sw - st(22));
      }
      y += h + st(12);
    };
    note(TR("THEY NEVER CHANGE THE WORLD. CLASSIC STAYS CLASSIC."), 66.0f);
    note(TR("SETTINGS: MAIN MENU, OR PAUSE MENU IN A MATCH."), 69.5f);
  }

  void BriefSceneEnd(ImDrawList* d, const Stage& st, ImVec2 o, float a) {
    const std::string head = TR("SEE YOU ON THE ISLANDS");
    const float cap = st(30), tw = kit::GameTextWidth(kit::GameFont::kHeadline, cap, head), fit = std::min(1.0f, st(753) / std::max(1.0f, tw));
    kit::GameText(d, kit::GameFont::kHeadline, cap * fit, ImVec2(o.x, o.y + st(22)), BriefAlpha(kit::kInk, a), head);
    auto pic = [&](float x, const char* file, const std::string& ask, const std::string& title) {
      const ImVec2 q0(o.x + st(x), o.y + st(84)), q1(q0.x + st(368), o.y + st(264));
      BriefPicture(d, BriefingDir() / file, q0, q1, a);
      d->AddRect(q0, q1, BriefAlpha(kit::kBorder, a), 0, 0, 1.0f);
      BriefTag(d, st, q0, ask, a);
      const float c2 = st(22), w2 = kit::GameTextWidth(kit::GameFont::kHeadline, c2, title), f2 = std::min(1.0f, (st(340)) / std::max(1.0f, w2));
      kit::GameText(d, kit::GameFont::kHeadline, c2 * f2, ImVec2(q0.x + st(15), q1.y - st(12) - c2 * f2 + st(1.5f)), BriefAlpha(IM_COL32(0, 0, 0, 150), a), title);
      kit::GameText(d, kit::GameFont::kHeadline, c2 * f2, ImVec2(q0.x + st(14), q1.y - st(12) - c2 * f2), BriefAlpha(kit::kCream, a), title);
    };
    pic(0, "spot_classic.jpg", TR("WANT THE ORIGINAL?"), TR("CLASSIC"));
    pic(385, "spot_night.jpg", TR("WANT THE NEW STUFF?"), TR("REBORN OPERATIONS"));
  }

  // ---- the page
  void BriefingPage(ImDrawList* d, ImGuiIO& io, Input in) {
    NotePage(briefing_setup_ ? "setup two ways to play" : briefing_quick_ ? "two ways to play (quick play)" : "two ways to play (server browser)");
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    if (!briefing_started_) BriefingPlayFrom(briefing_max_ > 0 && !briefing_done_ ? briefing_max_ : 0);
    const double length = BriefingLength();
    const float k = BriefScale();
    briefing_t_ = BriefingNow();
    briefing_max_ = std::max(briefing_max_, briefing_t_);
    if (!briefing_done_ && briefing_max_ >= length - 0.05) {
      briefing_done_ = true;
      REXLOG_INFO("BF briefing: heard to the end ({:.1f} s)", length);
    }
    const double t = briefing_t_;
    // ---- the frame: the setup's (its rail, step 8 of 9), or the menu's with the paper in the middle
    SetupPanel p;
    if (briefing_setup_) {
      p = SetupFrame(d, io, st, 8);
    } else {
      MenuBackdrop(d, io.DisplaySize, st);
      bool online_ok = false;
      const std::string status = OnlineStatus(online_ok);
      MenuChrome(d, io, st, status, online_ok);
      p = {st.P(237.5f, 93), st.P(1042.5f, 650)};
      kit::PaperArt(d, p.a, p.b);
      MenuFoot(d, st);
    }
    // ---- the prompts (first: a click on one is that button's press this frame)
    std::vector<Cue> cues;
    // The first start: Continue once the page has been open kBriefingSkipAfter seconds, counting down until then.
    // (timed from the frame the page came up: OpenBriefing, Back from Ready and the tests' BF_MENU_PAGE all count)
    if (ImGui::GetFrameCount() - briefing_drawn_frame_ > 1) briefing_opened_at_ = FamilyClock();
    briefing_drawn_frame_ = ImGui::GetFrameCount();
    double wait = briefing_setup_ && !briefing_done_ && !briefing_wait_over_ ? kBriefingSkipAfter - (FamilyClock() - briefing_opened_at_) : 0.0;
    if (wait <= 0) wait = 0, briefing_wait_over_ = true;
    if (wait > 0)
      cues.push_back({kit::Button::kA, std::string(TR("CONTINUE")) + " \xC2\xB7 " + std::to_string(int(std::ceil(wait))), "", false});
    else
      cues.push_back({kit::Button::kA, TR("CONTINUE"), "", true});
    if (!briefing_setup_) cues.push_back({kit::Button::kX, TR("SKIP")});
    cues.push_back({kit::Button::kY, TR("REPLAY")});
    int beat = 0, cue = 0;
    for (int i = 0; i < int(std::size(kBriefCues)); ++i)
      if (t >= kBriefCues[i].t * k) cue = i, beat = kBriefCues[i].beat;
    if (beat == kBriefReborn) cues.push_back({kit::Button::kLB, TR("COMPARE")});
    cues.push_back({kit::Button::kB, TR("BACK")});
    Prompts(d, st, st.P(48, 662), cues, in, 15);
    // ---- the title block
    if (briefing_setup_) {
      SetupTitle(d, st, p, 8, TR("TWO WAYS TO PLAY"), "");
    } else {
      kit::Spaced(d, f.typed, st(10), ImVec2(p.a.x + st(24), p.a.y + st(18)), kit::kInkSection,
                  briefing_quick_ ? TR("QUICK PLAY") : TR("SERVER BROWSER"), st(2));
      kit::GameText(d, kit::GameFont::kHeadline, st(26), ImVec2(p.a.x + st(24), p.a.y + st(34)), kit::kInk, TR("TWO WAYS TO PLAY"));
    }
    if (cue != briefing_cue_) {
      briefing_cue_ = cue;
      REXLOG_INFO("BF briefing: {:.1f} s, line {}: {}", t, cue + 1, kBriefCues[cue].line);
    }
    // ---- the scenes: the one the voice is on, the one before fading out over its first 0.45 s
    const ImVec2 o(p.a.x + st(26), p.a.y + st(86));
    auto start_of = [&](int b) {
      for (const BriefCue& c : kBriefCues)
        if (c.beat == b) return double(c.t * k);
      return 0.0;
    };
    auto draw_scene = [&](int b, float a, bool live) {
      if (a <= 0) return;
      switch (b) {
        case kBriefTwo: BriefSceneTwo(d, st, o, a); break;
        case kBriefClassic: BriefSceneClassic(d, st, o, a, t, k); break;
        case kBriefReborn: BriefSceneReborn(d, io, st, o, a, t, k, in, live); break;
        case kBriefRule: BriefSceneRule(d, st, o, a, t, k); break;
        case kBriefControl: BriefSceneControl(d, st, o, a, t, k); break;
        case kBriefEnd: BriefSceneEnd(d, st, o, a); break;
        default: break;
      }
    };
    const float fade_in = std::clamp(float(t - start_of(beat)) / 0.45f, 0.0f, 1.0f);
    if (beat > 0 && fade_in < 1) draw_scene(beat - 1, 1 - fade_in, false);
    draw_scene(beat, fade_in, true);
    if (beat != kBriefReborn) briefing_wipe_beat_ = -1;
    // ---- the caption: the line being spoken
    {
      const ImVec2 c0(p.a.x + st(26), p.a.y + st(452));
      d->AddRectFilled(ImVec2(c0.x, c0.y), ImVec2(c0.x + st(753), c0.y + 1), IM_COL32(34, 36, 27, 64));
      const ImVec2 sp(c0.x + st(2), c0.y + st(15));  // a speaker
      d->AddRectFilled(ImVec2(sp.x, sp.y + st(5)), ImVec2(sp.x + st(5), sp.y + st(13)), kit::kInk);
      d->AddTriangleFilled(ImVec2(sp.x + st(4), sp.y + st(9)), ImVec2(sp.x + st(12), sp.y + st(1)), ImVec2(sp.x + st(12), sp.y + st(17)), kit::kInk);
      d->PathArcTo(ImVec2(sp.x + st(13), sp.y + st(9)), st(5), -1.0f, 1.0f, 8);
      d->PathStroke(kit::kInk, 0, st(1.6f));
      d->PathArcTo(ImVec2(sp.x + st(13), sp.y + st(9)), st(9), -1.0f, 1.0f, 10);
      d->PathStroke(kit::kInk, 0, st(1.6f));
      const std::string line = TR(kBriefCues[cue].line);
      const float size = st(16), wrap = st(753 - 36), h = kit::WrappedHeight(f.ui, size, line, wrap);
      const float s2 = h > size * 1.45f * 2.2f ? st(14) : size;  // a long translation: a size smaller, still two lines
      const float h2 = kit::WrappedHeight(f.ui, s2, line, wrap);
      kit::Wrapped(d, f.ui, s2, ImVec2(c0.x + st(34), c0.y + st(24) - h2 * 0.5f), kit::kInk, line, wrap);
    }
    // ---- the timeline: heard so far, the chapters (a chapter heard can be heard again), the time left
    int clicked_chapter = -1;
    {
      const ImVec2 b0(p.a.x + st(26), p.a.y + st(514)), b1(b0.x + st(661), b0.y + st(8));
      d->AddRectFilled(b0, b1, IM_COL32(34, 36, 27, 36));
      d->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * float(briefing_max_ / length), b1.y), IM_COL32(93, 138, 50, 72));
      d->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * float(t / length), b1.y), kit::kGreen);
      for (int b = 0; b < kBriefBeats; ++b) {
        const double s0 = start_of(b);
        const bool heard = s0 <= briefing_max_ + 0.01;
        const float x = b0.x + (b1.x - b0.x) * float(s0 / length);
        const ImU32 col = heard ? kit::kInk : IM_COL32(90, 84, 64, 140);
        d->AddRectFilled(ImVec2(x, b0.y - st(4)), ImVec2(x + st(2), b0.y + st(12)), col);
        const std::string label = TR(kBriefChapters[b]);
        kit::Spaced(d, f.typed, st(8), ImVec2(x + st(5), b0.y + st(16)), col, label, st(1.2f));
        const ImVec2 h0(x - st(4), b0.y - st(6)), h1(x + st(5) + kit::SpacedWidth(f.typed, st(8), label, st(1.2f)), b0.y + st(30));
        if (ImGui::IsMouseHoveringRect(h0, h1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked_chapter = b;
      }
      const std::string tl = briefing_done_ ? "" : fmt::format("{}:{:02}", int(std::ceil(length - t)) / 60, int(std::ceil(length - t)) % 60);
      const float tw = kit::SpacedWidth(f.typed, st(11), tl, st(1.6f));
      kit::Spaced(d, f.typed, st(11), ImVec2(p.a.x + st(779) - tw, b0.y - st(5)), kit::kInk, tl, st(1.6f));
    }
    // ---- the buttons
    auto go_chapter = [&](int b, const char* why) {
      const double s0 = start_of(b);  // any chapter, heard or not (nothing on this page waits)
      REXLOG_INFO("BF briefing: {} ({}, {:.1f} s)", why, kBriefChapters[b], s0);
      BriefingPlayFrom(s0);
    };
    if (clicked_chapter >= 0) go_chapter(clicked_chapter, "a chapter heard again");
    else if (in.left) go_chapter(std::max(0, t - start_of(beat) > 2.0 ? beat : beat - 1), "back a chapter");
    else if (in.right && beat + 1 < kBriefBeats) go_chapter(beat + 1, "on a chapter");
    if (in.y) {
      REXLOG_INFO("BF briefing: replay from the start");
      BriefingPlayFrom(0);
      return;
    }
    if (in.accept && wait > 0) {
      if (FamilyClock() - briefing_wait_said_ > 1) {
        briefing_wait_said_ = FamilyClock();
        REXLOG_INFO("BF briefing: A in the first {:.0f} s: Continue opens in {:.1f} s", kBriefingSkipAfter, wait);
      }
    } else if (in.accept) {
      return BriefingFinish(briefing_done_ ? "heard to the end" : "continued before the end");
    }
    if (in.x && !briefing_setup_) return BriefingFinish("skipped");
    if (in.back) {
      BriefingStop();
      REXLOG_INFO("BF briefing: back ({})", briefing_setup_ ? "to step 7" : "to the menu, to be shown again next time");
      if (FirstBack()) return;  // ours
      if (briefing_setup_) {
        briefing_max_ = 0, briefing_done_ = false;
        SetupBack();
        return;
      }
      modes_quick_ = briefing_quick_;
      BackFromModes();
    }
  }
