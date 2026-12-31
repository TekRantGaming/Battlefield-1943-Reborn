  // Audio, Controls, Gameplay, Accessibility, Diagnostics and the search, each as one list like the graphics (graphics_page.inc,
  // docs/r2d/settings-pages.md, TekRantGaming's order of 28 Dec 2026): marks at the left, the rows, a paper that says what the
  // chosen one does. The rows are Reborn's own (AudioRows, DeviceControlsRows and so on), so nothing is saved in another way
  // than before; here they are put in order and explained. A row that the tables do not know is still shown.
  // A part of Reborn's menu class, after graphics_page.inc. BF_FEATURES_LIST_PAGES=0: Reborn's pages.

  static bool ListPagesOn() {
    static const bool on = [] { const char* v = std::getenv("BF_FEATURES_LIST_PAGES"); return GfxListOn() && !(v && *v == '0'); }();
    return on;
  }
  static constexpr const char* kListDefaults =
      N_("Resets everything on this page. Your name, language, sound devices and keys stay the same.");

  enum ListMark {
    kMarkVolume = 100, kMarkEar, kMarkMic, kMarkMenu, kMarkStar, kMarkPlug, kMarkMouse, kMarkPlane, kMarkKeys, kMarkInvert, kMarkAim, kMarkShake,
    kMarkButtons, kMarkStick, kMarkLayout, kMarkPerson, kMarkWide, kMarkHud, kMarkMotion, kMarkFlash, kMarkColours, kMarkWaves, kMarkText,
    kMarkLog, kMarkFolder, kMarkShare, kMarkReset, kMarkGraphics
  };

  // ---- the pages: their sections, and what is said of their rows
  struct ListPage {
    GfxLook look;
    std::vector<GfxWords> words;
    std::vector<std::pair<const char*, int>> homes;  // Reborn's section -> ours, for the rows that `words` does not name
    int Last() const { return int(look.sections.size()) - 1; }
    int device_from = 0, device_to = 99;  // the sections whose paper shows the keyboard and mouse or the controller
  };
  static GfxWords Say(const char* old, int section, const char* say = nullptr, std::initializer_list<const char*> about = {}, const char* name = nullptr) {
    GfxWords w{old, section, name, say, nullptr, nullptr};
    int i = 0;
    for (const char* a : about) w.about[i++] = a;
    return w;
  }

  static const ListPage& ListAudio() {
    enum { kVolume, kSound, kVoice, kMenu, kWon, kReset };
    static const ListPage page = {
        {"AUDIO",
         {N_("Volume"), N_("Game sound"), N_("Voice chat"), N_("Menu"), N_("Achievements"), N_("Reset")},
         {kMarkVolume, kMarkEar, kMarkMic, kMarkMenu, kMarkStar, kMarkReset},
         {"destruction", "maps/iwo-day", "squad", "island", "maps/coral-dawn", "storm"}},
        {Say("Master volume", kVolume, N_("How loud the whole game is.")),
         Say("Music volume", kVolume, N_("How loud the music is, in the menus and in matches.")),
         Say("Effects volume", kVolume, N_("How loud guns, explosions and vehicles are.")),
         Say("Voices volume", kVolume, N_("How loud the soldiers and their radio calls are.")),
         Say("Weather volume", kVolume, N_("How loud rain, wind and thunder are in a match.")),
         Say("Game sound output", kSound, N_("Choose which speakers or headphones play the game.")),
         Say("Sound system", kSound, N_("Pick what you listen on, and the game mixes its sound to suit it.")),
         Say("Voiceover language", kSound, N_("Localized uses the language of your game. Original keeps the voices as they were first recorded.")),
         Say("Voice chat", kVoice, N_("Talk to players near you, friends and enemies. The farther away someone is, the quieter you hear them."),
             {N_("Your mic works while you hold the key"), N_("Your mic turns on when you speak"), N_("No voice chat")}),
         Say("Chat output", kVoice, N_("Choose where you hear other players, for example on your headset."), {}, N_("Voice chat output")),
         Say("Chat input", kVoice, N_("Choose the microphone for voice chat."), {}, N_("Microphone")),
         Say("Voice volume", kVoice, N_("How loud other players are in voice chat."), {}, N_("Voice chat volume")),
         Say("Microphone sensitivity", kVoice, N_("Only for Open mic. Raise it if others cannot hear you. Lower it if your mic picks up background noise.")),
         Say("Menu music", kMenu, N_("Plays the original menu music in the menus.")),
         Say("Menu music volume", kMenu, N_("How loud the menu music is.")),
         Say("Menu sounds", kMenu, N_("Plays the original click sounds in the menus.")),
         Say("Menu sound volume", kMenu, N_("How loud the menu sounds are.")),
         Say("Voice-over", kMenu, N_("Plays the voice on the setup pages, the first time you start the game."), {}, N_("Narrator")),
         Say("Voice-over volume", kMenu, N_("How loud the narrator on the setup pages is."), {}, N_("Narrator volume")),
         Say("Achievement popups", kWon, N_("Shows a message at the top right when you unlock an achievement.")),
         Say("Achievement sound", kWon, N_("Plays a sound with the achievement message. To use your own, put achievement.wav in the sounds folder of the game's user folder.")),
         Say("Achievement sound volume", kWon, N_("How loud the achievement sound is."))},
        {}};
    return page;
  }

  static const ListPage& ListKeyboard() {
    enum { kInput, kMouse, kPlanes, kKeys, kMenus, kReset };
    static const ListPage page = {
        {"CONTROLS",
         {N_("Input"), N_("Mouse"), N_("Planes"), N_("Keys"), N_("Menu keys"), N_("Reset")},
         {kMarkPlug, kMarkMouse, kMarkPlane, kMarkKeys, kMarkMenu, kMarkReset},
         {}},
        {Say("Keyboard & mouse", kInput, N_("Lets you play with keyboard and mouse. Controllers always work too.")),
         Say("Button prompts", kInput, N_("Which button icons the menus show. Automatic matches the device you used last.")),
         Say("Camera turning", kInput, N_("Every frame makes the camera as smooth as your FPS. Original turns it 30 times per second, like the Xbox 360 version.")),
         Say("Native keys", kInput, N_("Sends your keys straight to the game. Off makes them act like controller buttons, as in older versions. Leave it on unless a key does not work."), {}, N_("Direct key input")),
         Say("Mouse sensitivity", kMouse, N_("How fast the camera turns when you move the mouse. There is no mouse acceleration.")),
         Say("Aiming sensitivity", kMouse, N_("Mouse speed while you aim. 100% feels the same at every zoom level.")),
         Say("Vertical sensitivity", kMouse, N_("How fast the mouse moves up and down compared to left and right. 100% is the same speed.")),
         Say("Vehicle sensitivity", kMouse, N_("Mouse speed in vehicles and at their guns. Planes have their own setting.")),
         Say("Raw mouse input", kMouse, N_("Ignores the pointer speed and acceleration of macOS.")),
         Say("Aim", kMouse, N_("Hold: aim while you hold the right mouse button. Toggle: click once to aim and again to stop."), {}, N_("Aim button")),
         Say("Mouse camera", kMouse, N_("Moves the camera with the mouse. Turn it off only if you want to look around with keys.")),
         Say("Invert camera", kMouse, N_("Swaps up and down when you look around on foot.")),
         Say("Invert vehicle", kMouse, N_("Swaps up and down in vehicles and at mounted guns. Planes have their own setting.")),
         Say("Mouse left and right in planes", kPlanes, N_("What your plane does when you move the mouse left or right. Roll tilts the wings, yaw turns the nose left or right, pitch makes you climb or dive.")),
         Say("Mouse forward and back in planes", kPlanes, N_("What your plane does when you move the mouse forward or back. Pitch makes you climb or dive, roll tilts the wings, yaw turns the nose left or right.")),
         Say("Plane mouse sensitivity", kPlanes, N_("How strongly your plane reacts to the mouse.")),
         Say("Invert flight", kPlanes, N_("Normal: pull the mouse back to climb, like a flight stick. Inverted: push it forward to climb.")),
         Say("Invert flight left and right", kPlanes, N_("Swaps left and right when you fly with the mouse.")),
         Say("Invert Free-Look in planes", kPlanes, N_("Swaps up and down while you look around in a plane."))},
        {{"Input", kInput}, {"Mouse", kMouse}, {"Invert", kMouse}, {"Bindings", kKeys}, {"Menu keys", kMenus}}};
    return page;
  }

  static const ListPage& ListController() {
    enum { kInput, kLook, kAim, kInvert, kShake, kButtons, kSticks, kLayouts, kReset };
    static const ListPage page = {
        {"CONTROLS",
         {N_("Input"), N_("Look"), N_("Aim"), N_("Invert"), N_("Vibration"), N_("Buttons"), N_("Sticks"), N_("Game layouts"), N_("Reset")},
         {kMarkPlug, kMarkWide, kMarkAim, kMarkInvert, kMarkShake, kMarkButtons, kMarkStick, kMarkLayout, kMarkReset},
         {}},
        {Say("Controller input", kInput, N_("Reborn feels smoother and is made for modern controllers. Classic feels like the Xbox 360 version.")),
         Say("Button prompts", kInput, N_("Which button icons the menus show. Automatic matches the device you used last.")),
         Say("Camera turning", kInput, N_("Every frame makes the camera as smooth as your FPS. Original turns it 30 times per second, like the Xbox 360 version.")),
         Say("Camera sensitivity", kLook, N_("How fast the right stick turns the camera.")),
         Say("Vertical sensitivity", kLook, N_("How fast the right stick looks up and down.")),
         Say("Vehicle camera sensitivity", kLook, N_("How fast the right stick turns the camera in vehicles. Planes do not use this.")),
         Say("Game sensitivity", kLook, N_("The sensitivity setting from the original game. Leave it at 50% and use Camera sensitivity instead.")),
         Say("Stick response", kLook, N_("How the camera reacts as you push the right stick."),
             {N_("Half a push is half the speed"), N_("Slower near the centre, fast at the edge"), N_("Even slower near the centre")}),
         Say("Turn boost", kLook, N_("Turns you faster while you hold the right stick all the way to the side. Not while you aim.")),
         Say("Camera response", kLook, N_("Modern turns evenly in every direction. Original feels like the Xbox 360 version.")),
         Say("Stick deadzone", kLook, N_("Raise it if the camera moves by itself (stick drift).")),
         Say("Outer deadzone", kLook, N_("Raise it if pushing the stick all the way does not reach full speed.")),
         Say("Aiming sensitivity", kAim, N_("How fast the right stick turns while you aim down sights.")),
         Say("Scope sensitivity", kAim, N_("How fast the right stick turns while you look through a scope.")),
         Say("Aim", kAim, N_("Hold: aim while you hold the left trigger. Toggle: press it once to aim and again to stop."), {}, N_("Aim button")),
         Say("Aim assist", kAim, N_("Helps you aim at enemies when you play with a controller.")),
         Say("Aim assist strength", kAim, N_("How strong the aim assist is. 100% is like the Xbox 360 version.")),
         Say("Gyro aiming", kAim, N_("Aim by moving the controller itself. Needs a controller with a motion sensor, like a DualSense or Switch Pro. Xbox controllers do not have one.")),
         Say("Gyro sensitivity", kAim, N_("How far the camera turns when you move the controller. At 100% it turns exactly as far as the controller.")),
         Say("Invert camera", kInvert, N_("Swaps up and down when you look around on foot.")),
         Say("Camera horizontal", kInvert, N_("Swaps left and right when you turn the camera."), {}, N_("Invert camera left and right")),
         Say("Invert vehicle", kInvert, N_("Swaps up and down when you drive a tank, jeep or boat.")),
         Say("Invert flight", kInvert, N_("Normal: push the stick up to climb. Inverted: push it up to dive, like in a real plane.")),
         Say("Left stick", kInvert, N_("Swaps the directions of the left stick. X is left and right, Y is up and down."), {}, N_("Invert left stick")),
         Say("Vibration", kShake, N_("Your controller vibrates when you shoot, get hit or are near an explosion.")),
         Say("Vibration strength", kShake, N_("How strong the vibration is. Above 100% is stronger than on the Xbox 360.")),
         Say("Vibration in the trigger", kShake, N_("You also feel your shots in the right trigger. Works with Xbox One and Xbox Series controllers."), {}, N_("Trigger vibration")),
         Say("DualSense effects", kShake, N_("The triggers push back like a real gun, and the light turns red on strong vibration. Only for PS5 controllers, and not tested on a real one yet.")),
         Say("Game vibration", kShake, N_("The vibration setting from the original game. It works together with the settings above.")),
         Say("Soldier controls", kLayouts, N_("The original button layouts for playing on foot.")),
         Say("Land and boat controls", kLayouts, N_("The original button layouts for tanks, jeeps and boats.")),
         Say("Plane controls", kLayouts, N_("The original button layouts for planes."))},
        {{"Input", kInput}, {"Look", kLook}, {"Aim", kAim}, {"Invert", kInvert}, {"Vibration", kShake}, {"Buttons", kButtons}, {"Sticks", kSticks}, {"Game layouts", kLayouts}}};
    return page;
  }

  static const ListPage& ListGameplay() {
    enum { kPlayer, kView, kHud, kAim, kMenu, kReset };
    static const ListPage page = {
        {"GAMEPLAY",
         {N_("Player"), N_("Field of view"), N_("HUD"), N_("Aim"), N_("Menu"), N_("Reset")},
         {kMarkPerson, kMarkWide, kMarkHud, kMarkAim, kMarkMenu, kMarkReset},
         {"squad", "maps/wake-day", "maps/guadalcanal-day", "maps/iwo-dawn", "dawn", "storm"}},
        {Say("Name", kPlayer, N_("The name other players see. A new name counts from the next start of the game.")),
         Say("Language", kPlayer, N_("The menus change right away. The game itself changes after a restart.")),
         Say("Discord status", kPlayer, N_("Shows your Discord friends which map and team you are playing. It never shows server addresses or the names of other players.")),
         Say("Text chat", kPlayer, N_("Shows chat messages in matches. Press T to write to everyone, Y to your team and U to your squad.")),
         Say("Field of view", kView, N_("How much you see to the left and right. Higher shows more, but everything looks smaller. The original game uses 86\xC2\xB0.")),
         Say("Custom FOV", kView, N_("Lets you set your weapon, aiming and vehicles separately. Off, they all follow Field of view.")),
         Say("Weapon FOV", kView, N_("Higher makes your gun and hands look smaller and farther away.")),
         Say("ADS FOV", kView, N_("Higher makes your gun look smaller while you aim down sights. Scopes do not change.")),
         Say("Vehicle FOV (1st person)", kView, N_("How much you see from inside a vehicle, like a cockpit or a gunner's seat.")),
         Say("Vehicle FOV (3rd person)", kView, N_("How much you see from behind a tank, jeep, boat or plane.")),
         Say("HUD layout", kHud, N_("On an ultrawide monitor, Edges moves the minimap and ammo to the sides of the screen. Centered keeps them closer to the middle.")),
         Say("Minimap size", kHud, N_("How large the minimap is.")),
         Say("HUD detail", kHud, N_("High-Res makes text, crosshairs and icons sharp. Original looks like the Xbox 360 version.")),
         Say("Lettered flags", kHud, N_("Shows a letter on every flag, so you can tell your team which one you mean."), {}, N_("Flag letters")),
         Say("Performance metrics", kHud, N_("Shows your FPS in the top left corner. You can also press F2 while you play."), {N_("Shows nothing"), N_("Shows only your FPS"), N_("Also shows processor and graphics card times")}),
         Say("SMG aiming", kAim, N_("Zoom In is the original way to aim. Iron Sight looks down the sights of the gun. Your shots go to the same place.")),
         Say("Iron Sight crosshair", kAim, N_("Shows or hides the crosshair while you aim an SMG with Iron Sight.")),
         Say("Main menu background", kMenu, N_("What you see behind the main menu. Live is a moving beach on Wake Island. It does not lower your FPS in matches."))},
        {{"Experimental", kAim}, {"HUD", kHud}, {"Player", kPlayer}, {"Field of view", kView}}};
    return page;
  }

  static const ListPage& ListAccessibility() {
    enum { kMotion, kFlash, kColours, kRead, kHear, kSounds, kReset };
    static const ListPage page = {
        {"ACCESSIBILITY",
         {N_("Motion"), N_("Flashing lights"), N_("Colour vision"), N_("Readability"), N_("Hearing"), N_("Sound visualiser"), N_("Reset")},
         {kMarkMotion, kMarkFlash, kMarkColours, kMarkText, kMarkEar, kMarkWaves, kMarkReset},
         {"maps/wake-day", "storm", "island", "maps/guadalcanal-day", "squad", "destruction", "storm"}},
        {Say("Motion blur", kMotion, N_("Blurs the picture when you turn quickly. Turn it off if it makes you feel sick. Also found under Graphics.")),
         Say("Motion blur strength", kMotion, N_("How strong the blur is.")),
         Say("Object motion blur", kMotion, N_("Also blurs soldiers and vehicles that move fast. Needs Motion blur.")),
         Say("Hit and explosion blur", kMotion, N_("Blurs the screen when explosions or bullets hit near you, and when your health is low.")),
         Say("Camera shake", kMotion, N_("Shakes the camera during explosions and gunfire.")),
         Say("Camera shake strength", kMotion, N_("How hard the camera shakes. 100% is like the Xbox 360 version.")),
         Say("Head bob", kMotion, N_("How much the view bounces while you walk and run. Lower it if you get motion sick.")),
         Say("Storm shake", kMotion, N_("Shakes the view a little while you stand outside in a strong storm.")),
         Say("Reduce flashing lights", kFlash, N_("Softens bright flashes from guns, explosions, flares and lightning."),
             {N_("All flashes, as in the original game"), N_("Softer flashes"), N_("Steady brightness, no lightning bolts")}),
         Say("Lightning", kFlash, N_("Shows lightning in storms. Off keeps the rain and wind.")),
         Say("Colour vision", kColours, N_("Changes the colours of your team, enemies and squad, so they are easier to tell apart if you are colour blind.")),
         Say("Colour filter strength", kColours, N_("Changes the colours of the whole picture to help with colour blindness. 0% is off.")),
         Say("HUD scale", kRead, N_("How large the HUD and the crosshair are. The minimap has its own size under Gameplay.")),
         Say("Squad colour", kRead, N_("The colour of you and your squad on the HUD and the maps. If Colour vision is on, it uses its own colours."),
             {N_("The default"), N_("Light blue, like on the Xbox 360"), N_("A soft blue green"), N_("A darker green")}),
         Say("Mono audio", kHear, N_("Plays the same sound in both ears. Useful if you hear with one ear or use one earbud.")),
         Say("Sound visualiser", kSounds, N_("Shows where sounds come from with marks around the crosshair. Bigger marks are closer, and enemies have their own colour.")),
         Say("Gunfire", kSounds, N_("Shows gunshots.")), Say("Explosions", kSounds, N_("Shows grenades, shells and bombs.")),
         Say("Footsteps", kSounds, N_("Shows the footsteps of soldiers near you.")), Say("Vehicles and aircraft", kSounds, N_("Shows moving vehicles, boats and planes.")),
         Say("Team mates' sounds", kSounds, N_("Also shows sounds from your own team."))},
        {}};
    return page;
  }

  static const ListPage& ListDiagnostics() {
    enum { kLogs, kFile, kShare, kReset };
    static const ListPage page = {
        {"DIAGNOSTICS",
         {N_("Logs for reports"), N_("Log file"), N_("Sharing"), N_("Reset")},
         {kMarkLog, kMarkFolder, kMarkShare, kMarkReset},
         {"maps/coral-night", "maps/iwo-night", "island", "storm"}},
        {Say("Audio logging", kLogs, N_("Records sound problems like crackling in the log file, so we can fix them. Costs a little FPS.")),
         Say("Rendering logging", kLogs, N_("Records your FPS and what causes slowdowns. Costs a little FPS.")),
         Say("Network logging", kLogs, N_("Records your ping and connection problems. Costs a little FPS.")),
         Say("Input logging", kLogs, N_("Records your control settings, and when a controller connects or disconnects.")),
         Say("System logging", kLogs, N_("Records your PC's hardware, memory use and temperature. Costs a little FPS.")),
         Say("Black box", kLogs, N_("Saves the last 30 seconds when something goes wrong, or when you press F10. This helps us find the cause.")),
         Say("Logging verbosity", kLogs, N_("How much is written to the log file."),
             {N_("Every problem"), N_("Also what slowed the game down"), N_("Everything, makes a much larger file")}, N_("Log detail")),
         Say("Log file size", kFile, N_("The maximum size of the log file. Automatic is 25 MB, or 5 MB if logging is off.")),
         Say("Privacy", kFile, N_("Names, addresses, keys and chat are kept out of the log file. It only leaves your PC when you send a report.")),
         Say("Open the log folder", kFile, N_("Opens the folder with your log files.")),
         Say("Share graphics data", kShare, N_("Helps us reduce stutter in updates. Sends shader data, your game version, the maps you played and a random number for this PC. Never your name.")),
         Say("Telemetry", kShare, N_("Has no effect. It used to send data to EA, but those servers are closed."))},
        {}};
    return page;
  }

  // The second player's own page (second_player_page.inc): what they may set, of all the pages above, as one list.
  static constexpr int kTabOwn = -2;
  static constexpr const char* kOwnQuiet = N_("Off by default, because player 1's game already plays it. Turn it up if you use your own headphones.");
  static ListPage ListOwnMade(bool keys) {
    ListPage page;
    const auto take = [&page](const ListPage& from, std::initializer_list<int> to) {
      const std::vector<int> map(to);
      for (const GfxWords& w : from.words)
        if (size_t(w.section) < map.size() && map[size_t(w.section)] >= 0) page.words.push_back(w), page.words.back().section = map[size_t(w.section)];
      for (const auto& [theirs, ours] : from.homes)
        if (size_t(ours) < map.size() && map[size_t(ours)] >= 0) page.homes.push_back({theirs, map[size_t(ours)]});
    };
    int sound;  // the first section that is not about the device
    page.words.push_back(Say("Name", 0));  // its text depends on who plays (OwnRows)
    if (keys) {
      sound = 4;
      page.look = {"PLAYER 2", {N_("Player"), N_("Mouse"), N_("Planes"), N_("Keys")}, {kMarkPerson, kMarkMouse, kMarkPlane, kMarkKeys}, {"squad", "squad", "squad", "squad"}};
      take(ListKeyboard(), {0, 1, 2, 3});
    } else {
      sound = 5;
      page.look = {"PLAYER 2", {N_("Player"), N_("Look"), N_("Aim"), N_("Vibration"), N_("Buttons")}, {kMarkPerson, kMarkWide, kMarkAim, kMarkShake, kMarkButtons}, {"squad", "squad", "squad", "squad", "squad"}};
      take(ListController(), {0, 1, 2, 1, 3, 4, 4, 4});
    }
    page.device_from = 1, page.device_to = sound - 1;
    for (const auto& [name, mark, picture] : {std::tuple<const char*, int, const char*>{N_("Sound"), kMarkVolume, "destruction"}, {N_("Field of view"), kMarkWide, "maps/wake-day"},
                                              {N_("HUD"), kMarkHud, "maps/guadalcanal-day"}, {N_("Motion"), kMarkMotion, "maps/iwo-day"}, {N_("Reset"), kMarkReset, "storm"}})
      page.look.sections.push_back(name), page.look.icons.push_back(mark), page.look.pictures.push_back(picture);
    take(ListAudio(), {sound});
    for (GfxWords& w : page.words)
      if (std::string_view(w.old) == "Music volume" || std::string_view(w.old) == "Voices volume") w.say = kOwnQuiet;
      else if (std::string_view(w.old) == "Master volume") w.say = N_("How loud your own game is.");
    take(ListGameplay(), {-1, sound + 1, sound + 2, sound + 2});
    take(ListAccessibility(), {sound + 3, sound + 3, sound + 2, sound + 2});
    return page;
  }
  static const ListPage& ListOwn(bool keys) {
    static const ListPage with_keys = ListOwnMade(true), with_pad = ListOwnMade(false);
    return keys ? with_keys : with_pad;
  }

  static const ListPage& ListOf(int tab, int device) {
    switch (tab) {
      case kTabOwn: return ListOwn(device == 0);
      case kTabAudio: return ListAudio();
      case kTabControls: return device == 1 ? ListController() : ListKeyboard();
      case kTabAccessibility: return ListAccessibility();
      case kTabDiagnostics: return ListDiagnostics();
      default: return ListGameplay();
    }
  }

  // ---- the rows
  // Why a row is grey, short enough for the row: the first sentence, or what comes before a colon. The paper has all of it.
  static std::string ListReason(const std::string& note) {
    size_t end = note.size();
    for (const char* mark : {". ", "\xE3\x80\x82", ": ", " : ", "\xEF\xBC\x9A"})
      if (const size_t at = note.find(mark); at != std::string::npos && at > 0) end = std::min(end, at);
    std::string out = note.substr(0, end);
    while (!out.empty() && out.back() == '.') out.pop_back();
    return out;
  }
  // The paper's foot says when a change counts, so the text above does not say it again.
  static std::string ListSaid(std::string text) {
    static constexpr const char* kEnds[] = {"Applies at once.", "Applies during play.", "S'applique immédiatement.", "S'applique tout de suite.", "Gilt sofort.",
                                             "Si applica subito.", "Vale subito.", "Se aplica al instante.", "Se aplica al momento.", "すぐに適用。",
                                             "すぐに適用されます。", "すぐに反映されます。"};
    for (const char* end : kEnds)
      if (const size_t at = text.rfind(end); at != std::string::npos && at > 0) {
        text.erase(at, std::strlen(end) + (at + std::strlen(end) < text.size() && text[at + std::strlen(end)] == ' '));
        while (!text.empty() && text.back() == ' ') text.pop_back();
        break;
      }
    return text;
  }
  std::vector<GfxRow> ListPut(const ListPage& page, std::vector<SettingRow> all, int device) {
    std::vector<std::vector<GfxRow>> parts(page.look.sections.size());
    std::vector<char> used(all.size(), 0);
    const auto put = [&](size_t i, int section, const GfxWords* words) {
      used[i] = 1;
      SettingRow& r = all[i];
      if (r.name == "Reset page") return;  // Restore defaults takes its place
      GfxRow g;
      g.words = words, g.section = section, g.device = section >= page.device_from && section <= page.device_to ? device : -1;
      g.tabs = r.name == "Keys for" || r.name == "Buttons for";
      if (r.disabled) g.more = TR(r.note), g.reason = ListReason(g.more);
      if (r.disabled && g.reason.empty()) g.reason = g.more = r.name == "Gyro sensitivity" ? TR("Turn on Gyro aiming first") : TR("Turn on Vibration first");
      if (r.activate && r.value.empty() && r.slots.empty()) r.value = r.name == "Open the log folder" ? TR("Open") : TR("Restore");
      g.row = std::move(r);
      parts[size_t(section)].push_back(std::move(g));
    };
    for (const GfxWords& w : page.words)
      for (size_t i = 0; i < all.size(); ++i)
        if (!used[i] && all[i].slots.empty() && all[i].name == w.old) {
          put(i, w.section, &w);
          break;
        }
    for (size_t i = 0; i < all.size(); ++i) {
      if (used[i]) continue;
      int section = std::max(0, page.Last() - 1);
      for (const auto& [theirs, ours] : page.homes)
        if (all[i].section == theirs) section = ours;
      put(i, section, nullptr);
    }
    std::vector<GfxRow> out;
    for (auto& part : parts)
      for (GfxRow& g : part) out.push_back(std::move(g));
    return out;
  }
  std::vector<SettingRow> ListSource(int tab, int device) {
    switch (tab) {
      case kTabOwn: return OwnAllRows();
      case kTabAudio: return AudioRows();
      case kTabControls: return DeviceControlsRows(device);
      case kTabAccessibility: return AccessibilityRows();
      case kTabDiagnostics: return DiagnosticsRows();
      default: return GfxGameplayRows();
    }
  }
  std::vector<GfxRow> ListRows(int tab, int device) {
    const ListPage& page = ListOf(tab, device);
    std::vector<GfxRow> rows = ListPut(page, ListSource(tab, device), device);
    GfxRow all;
    all.section = page.Last();
    if (tab == kTabControls) all.device = device;
    all.row = SettingRow{"", "Restore defaults", TR(kListDefaults)};
    all.row.value = TR("Restore");
    all.row.activate = [this] { gfx_defaults_ask_ = true, popup_row_ = 0; };
    rows.push_back(std::move(all));
    return rows;
  }

  // How each row comes, for "3 rows changed", the way back with X and Restore defaults: the same rows, built as if nothing had
  // ever been set. What a player or a PC is, a name or a sound device, has no such state.
  struct ListAsIt {
    int index;
    float value;
    std::string shown;
  };
  std::map<std::string, ListAsIt> list_as_;
  std::string list_as_of_;
  double list_as_at_ = -100;
  bool list_restore_ = false;
  static bool ListOwnThing(const SettingRow& r) {
    static const std::set<std::string> kNames = {"Name", "Language", "Game sound output", "Chat output", "Chat input", "Keys for", "Buttons for", "Privacy"};
    return !r.slots.empty() || (!r.choose && !r.slider) || kNames.count(r.name) != 0;
  }
  void ListAsItComes(std::vector<GfxRow>& rows, int tab, int device) {
    const double now = ImGui::GetTime();
    const std::string of = std::to_string(tab) + "/" + std::to_string(device);
    if (of != list_as_of_ || now < list_as_at_ || now - list_as_at_ > 0.5) {
      list_as_of_ = of, list_as_at_ = now;
      const bool waits = std::exchange(defer_graphics_, true);  // nothing that a row does while it is built is saved
      std::set<std::string> read;
      std::map<std::string, std::string> as_it_comes;
      std::swap(gfx_cvars_, read);
      std::swap(gfx_pending_, as_it_comes);
      const auto values = settings_.values;
      std::erase_if(settings_.values, [](const auto& v) { return v.first.rfind("game.", 0) == 0 || v.first.rfind("diag_", 0) == 0; });
      std::vector<GfxRow> built;
      for (size_t names = size_t(-1), turn = 0; turn < 4 && names != gfx_cvars_.size(); ++turn) {
        names = gfx_cvars_.size();
        gfx_pending_.clear();
        for (const std::string& name : gfx_cvars_)
          if (const auto def = rex::cvar::bridge::DefaultOf(name)) gfx_pending_[name] = *def;
        built = ListRows(tab, device);
      }
      settings_.values = values;
      std::swap(gfx_pending_, as_it_comes);
      std::swap(gfx_cvars_, read);
      defer_graphics_ = waits;
      list_as_.clear();
      for (GfxRow& g : built) {
        if (ListOwnThing(g.row)) continue;
        if (tab == kTabOwn && (g.row.name == "Music volume" || g.row.name == "Voices volume")) g.row.val = 0;  // split_screen.cpp: one PC has one pair of speakers
        list_as_[g.Key()] = {g.row.index, g.row.val, g.Shown()};
      }
    }
    for (GfxRow& g : rows)
      if (const auto it = list_as_.find(g.Key()); it != list_as_.end())
        g.known = true, g.as_index = it->second.index, g.as_value = it->second.value, g.as_shown = it->second.shown;
  }
  void ListBack(const GfxRow& g) {
    if (!g.Changed()) return;
    if (g.row.slider) GfxSlide(g, g.as_value, " (as it comes)");
    else if (g.row.choose && g.as_index < int(g.row.options.size())) GfxChoose(g, g.as_index);
  }

  // The search: the rows of all pages that have every word, by their names in both languages, their pages and what is said.
  static const GfxLook& ListSearchLook() {
    static const GfxLook look = {"SEARCH",
                                 {N_("GRAPHICS"), N_("AUDIO"), N_("Keyboard and mouse"), N_("Controller"), N_("GAMEPLAY"), N_("ACCESSIBILITY"), N_("DIAGNOSTICS")},
                                 {kMarkGraphics, kMarkVolume, kMarkMouse, kMarkButtons, kMarkPerson, kMarkEar, kMarkLog},
                                 {"island", "destruction", "maps/iwo-day", "maps/iwo-day", "squad", "maps/wake-day", "maps/coral-night"}};
    return look;
  }
  std::vector<GfxRow> ListFound() {
    std::vector<std::string> words;
    std::istringstream typed(AsciiLower(settings_search_));
    for (std::string w; typed >> w;) words.push_back(w);
    std::vector<GfxRow> out;
    if (words.empty()) return out;
    static const std::pair<const char*, const char*> kShort[] = {{"field of view", " fov"}, {"antialias", " aa"}, {"ambient occlusion", " ao"}, {"global illumination", " gi"},
                                                                 {"depth of field", " dof"}, {"frame rate", " fps"}, {"vsync", " v-sync vertical sync"}, {"hud", " heads up display"}};
    const auto take = [&](std::vector<GfxRow> rows, int section, const GfxLook& look, std::initializer_list<const char*> leave) {
      for (GfxRow& g : rows) {
        if (g.Strip() || g.tabs || !g.row.slots.empty() || std::any_of(leave.begin(), leave.end(), [&](const char* n) { return g.row.name == n; })) continue;
        const char* const head = look.sections[size_t(g.section)];
        std::string hay = AsciiLower(g.row.name + " " + g.Name() + " " + TR(g.Name()) + " " + head + " " + TR(head) + " " + ListText(g) + " " +
                                     ListSearchLook().sections[size_t(section)] + " " + TR(ListSearchLook().sections[size_t(section)]));
        for (const auto& [whole, brief] : kShort)
          if (hay.find(whole) != std::string::npos) hay += brief;
        if (!std::all_of(words.begin(), words.end(), [&](const std::string& w) { return hay.find(w) != std::string::npos; })) continue;
        g.section = section;
        out.push_back(std::move(g));
      }
    };
    take(GfxRows(true), 0, GfxOwnLook(), {"Show fine tuning", "Restore defaults"});
    int section = 1;
    for (const auto& [tab, device] : {std::pair<int, int>{kTabAudio, -1}, {kTabControls, 0}, {kTabControls, 1}, {kTabGameplay, -1}, {kTabAccessibility, -1}, {kTabDiagnostics, -1}}) {
      if (device == 1) take(ListRows(tab, device), section++, ListOf(tab, device).look, {"Restore defaults", "Button prompts", "Camera turning"});  // these two are the keyboard's too
      else take(ListRows(tab, device), section++, ListOf(tab, device).look, {"Restore defaults"});
    }
    return out;
  }
  // The rows whose names change with the tab: the boxes of a binding, the choice of whose they are, and the way back.
  static const char* ListKeySay(const GfxRow& g) {
    const SettingRow& r = g.row;
    const std::string& s = r.section;
    const bool pad = s == "Buttons" || s == "Sticks";
    if (r.name == "Keys for") return N_("Choose which keys to change: on foot, tanks and jeeps, planes, or boats. Gunners and passengers use the keys for on foot.");
    if (r.name == "Buttons for") return N_("Choose which buttons to change: on foot, tanks and jeeps, planes, or boats. Gunners and passengers use the buttons for on foot.");
    if (r.name == "Clashes") return N_("Shows keys that do two things at once in a plane. That is allowed, but both things happen when you press the key.");
    if (r.name == "Reset plane flight") return N_("Resets the keys and the mouse for pitch, yaw and roll. Your other plane keys stay the same.");
    if (!pad && s != "Bindings" && s != "Menu keys") return nullptr;
    if (r.slots.empty()) return !r.activate ? nullptr : s == "Buttons" ? N_("Resets the buttons on this tab. The other tabs stay the same.") : s == "Sticks" ? N_("Resets the sticks on this tab. The other tabs stay the same.") : N_("Resets the keys and mouse buttons on this tab. The other tabs stay the same.");
    if (s == "Buttons") return N_("Select the box, then press the new button. The two actions swap their buttons.");
    if (s == "Sticks") return N_("Select the box, then push a stick to the right or up. Push it left or down to swap the directions.");
    if (r.slots.size() == 5) return N_("Click the first box and move the mouse the way you want to fly. Click the other boxes to set keys and mouse buttons.");
    if (s == "Menu keys") return N_("These keys work on the game's own screens, like the deploy screen. Enter, Esc and the arrow keys always work there too.");
    return N_("Click a box, then press the new key or mouse button. Each action can have two keys and two mouse buttons.");
  }
  static std::string ListText(const GfxRow& g) {
    const char* const own = g.words && g.words->say ? g.words->say : ListKeySay(g);
    std::string say = own ? std::string(TR(own)) : ListSaid(TR(g.row.help));
    if (own && !g.row.options.empty() && (g.row.name == "Game sound output" || g.row.name == "Chat output" || g.row.name == "Chat input"))
      say += " " + TRF("Now: {}.", g.row.options[size_t(std::clamp(g.row.index, 0, int(g.row.options.size()) - 1))]);  // whole, the row may cut it short
    return g.row.slots.empty() ? say : say + " " + TR("To unbind, press Delete or right click the box. On a controller press X.");
  }

  // ---- drawing
  static void ListIcon(ImDrawList* d, const Stage& st, int mark, ImVec2 c, float r, ImU32 col) {
    const float t = std::max(1.0f, st(1.3f));
    const auto at = [&](float x, float y) { return ImVec2(c.x + x * r, c.y + y * r); };
    const auto line = [&](float x0, float y0, float x1, float y1) { d->AddLine(at(x0, y0), at(x1, y1), col, t); };
    const auto box = [&](float x0, float y0, float x1, float y1, float round = 0) { d->AddRect(at(x0, y0), at(x1, y1), col, round * r, 0, t); };
    const auto ring = [&](float x, float y, float s) { d->AddCircle(at(x, y), s * r, col, 24, t); };
    const auto arc = [&](float x, float y, float s, float from, float to) { d->PathArcTo(at(x, y), s * r, from, to, 16), d->PathStroke(col, 0, t); };
    switch (mark) {
      case kMarkVolume:
        line(-0.9f, -0.3f, -0.45f, -0.3f), line(-0.9f, 0.3f, -0.45f, 0.3f), line(-0.9f, -0.3f, -0.9f, 0.3f);
        line(-0.45f, -0.3f, 0, -0.75f), line(-0.45f, 0.3f, 0, 0.75f), line(0, -0.75f, 0, 0.75f);
        arc(0.05f, 0, 0.45f, -0.9f, 0.9f), arc(0.05f, 0, 0.85f, -0.9f, 0.9f);
        break;
      case kMarkEar: arc(0, 0.05f, 0.8f, -3.14159f, 0), box(-0.95f, 0.05f, -0.55f, 0.75f, 0.15f), box(0.55f, 0.05f, 0.95f, 0.75f, 0.15f); break;
      case kMarkMic: box(-0.32f, -0.95f, 0.32f, 0.2f, 0.32f), arc(0, -0.05f, 0.65f, 0, 3.14159f), line(0, 0.6f, 0, 0.95f), line(-0.4f, 0.95f, 0.4f, 0.95f); break;
      case kMarkMenu:
        for (const float y : {-0.6f, 0.0f, 0.6f}) line(-0.4f, y, 0.9f, y), d->AddCircleFilled(at(-0.8f, y), r * 0.11f, col, 10);
        break;
      case kMarkStar: ring(0, -0.25f, 0.6f), line(-0.35f, 0.25f, -0.55f, 0.95f), line(-0.55f, 0.95f, 0, 0.65f), line(0, 0.65f, 0.55f, 0.95f), line(0.55f, 0.95f, 0.35f, 0.25f); break;
      case kMarkPlug: box(-0.6f, -0.3f, 0.6f, 0.4f, 0.15f), line(-0.3f, -0.3f, -0.3f, -0.85f), line(0.3f, -0.3f, 0.3f, -0.85f), line(0, 0.4f, 0, 0.95f); break;
      case kMarkMouse: box(-0.55f, -0.9f, 0.55f, 0.9f, 0.55f), line(0, -0.9f, 0, -0.15f), line(-0.55f, -0.15f, 0.55f, -0.15f); break;
      case kMarkPlane: line(0, -0.95f, 0, 0.8f), line(-0.95f, 0.05f, 0, -0.3f), line(0.95f, 0.05f, 0, -0.3f), line(-0.4f, 0.85f, 0, 0.6f), line(0.4f, 0.85f, 0, 0.6f); break;
      case kMarkKeys:
        box(-1, -0.6f, 1, 0.65f, 0.15f), line(-0.45f, 0.35f, 0.45f, 0.35f);
        for (const float x : {-0.6f, -0.2f, 0.2f, 0.6f}) d->AddCircleFilled(at(x, -0.15f), r * 0.1f, col, 10);
        break;
      case kMarkInvert: line(-0.4f, 0.8f, -0.4f, -0.7f), line(-0.75f, -0.35f, -0.4f, -0.75f), line(-0.05f, -0.35f, -0.4f, -0.75f), line(0.4f, -0.8f, 0.4f, 0.7f), line(0.05f, 0.35f, 0.4f, 0.75f), line(0.75f, 0.35f, 0.4f, 0.75f); break;
      case kMarkAim: ring(0, 0, 0.6f), line(0, -1, 0, -0.3f), line(0, 0.3f, 0, 1), line(-1, 0, -0.3f, 0), line(0.3f, 0, 1, 0); break;
      case kMarkShake: box(-0.35f, -0.8f, 0.35f, 0.8f, 0.15f), line(-0.65f, -0.45f, -0.65f, 0.45f), line(0.65f, -0.45f, 0.65f, 0.45f), line(-0.95f, -0.2f, -0.95f, 0.2f), line(0.95f, -0.2f, 0.95f, 0.2f); break;
      case kMarkButtons: ring(0, -0.6f, 0.27f), ring(0, 0.6f, 0.27f), ring(-0.6f, 0, 0.27f), ring(0.6f, 0, 0.27f); break;
      case kMarkStick: ring(0, -0.45f, 0.45f), line(0, 0, 0, 0.6f), line(-0.75f, 0.75f, 0.75f, 0.75f); break;
      case kMarkLayout: box(-0.95f, -0.45f, 0.95f, 0.5f, 0.45f), line(-0.6f, 0.02f, -0.2f, 0.02f), line(-0.4f, -0.18f, -0.4f, 0.22f), d->AddCircleFilled(at(0.45f, 0.02f), r * 0.14f, col, 10); break;
      case kMarkPerson: ring(0, -0.45f, 0.42f), arc(0, 0.95f, 0.8f, -3.14159f, 0); break;
      case kMarkWide: line(0, 0.8f, -0.95f, -0.6f), line(0, 0.8f, 0.95f, -0.6f), arc(0, 0.8f, 1.35f, -2.2f, -0.94f); break;
      case kMarkHud: box(-1, -0.7f, 1, 0.7f), ring(-0.6f, 0.32f, 0.2f), line(0.4f, 0.4f, 0.8f, 0.4f), line(-0.15f, 0, 0.15f, 0), line(0, -0.15f, 0, 0.15f); break;
      case kMarkMotion: line(-0.95f, -0.5f, 0.2f, -0.5f), line(-0.6f, 0, 0.6f, 0), line(-0.95f, 0.5f, 0.2f, 0.5f), line(0.6f, 0, 0.3f, -0.25f), line(0.6f, 0, 0.3f, 0.25f); break;
      case kMarkFlash: line(0.2f, -0.95f, -0.45f, 0.1f), line(-0.45f, 0.1f, 0.35f, 0.1f), line(0.35f, 0.1f, -0.25f, 0.95f); break;
      case kMarkColours: ring(0, -0.35f, 0.5f), ring(-0.35f, 0.3f, 0.5f), ring(0.35f, 0.3f, 0.5f); break;
      case kMarkWaves: d->AddCircleFilled(c, r * 0.14f, col, 10), arc(0, 0, 0.5f, -0.8f, 0.8f), arc(0, 0, 0.9f, -0.8f, 0.8f), arc(0, 0, 0.5f, 2.34f, 3.94f), arc(0, 0, 0.9f, 2.34f, 3.94f); break;
      case kMarkText: line(-0.9f, 0.7f, -0.3f, -0.75f), line(-0.3f, -0.75f, 0.3f, 0.7f), line(-0.68f, 0.2f, 0.08f, 0.2f), ring(0.65f, 0.42f, 0.28f), line(0.93f, 0.1f, 0.93f, 0.72f); break;
      case kMarkLog: box(-0.65f, -0.9f, 0.65f, 0.9f), line(-0.35f, -0.45f, 0.35f, -0.45f), line(-0.35f, 0, 0.35f, 0), line(-0.35f, 0.45f, 0.1f, 0.45f); break;
      case kMarkFolder: box(-0.95f, -0.45f, 0.95f, 0.75f), line(-0.95f, -0.45f, -0.95f, -0.75f), line(-0.95f, -0.75f, -0.25f, -0.75f), line(-0.25f, -0.75f, -0.05f, -0.45f); break;
      case kMarkShare: ring(-0.6f, 0, 0.27f), ring(0.6f, -0.6f, 0.27f), ring(0.6f, 0.6f, 0.27f), line(-0.36f, -0.12f, 0.36f, -0.48f), line(-0.36f, 0.12f, 0.36f, 0.48f); break;
      case kMarkReset: arc(0, 0.05f, 0.75f, -2.4f, 2.6f), line(-0.55f, -0.45f, -0.6f, -0.95f), line(-0.55f, -0.45f, -0.08f, -0.55f); break;
      default: GfxIcon(d, st, kGfxScreen, c, r, col); break;
    }
  }

  // The boxes of a binding, from the right: two for the mouse, two for keys, one for what else can do it. A controller's has one.
  struct ListBoxes {
    float x1, w, gap, pair;
    bool pad;
    float Right(int from_right) const { return x1 - float(from_right) * (w + gap) - (from_right >= 4 ? 2 * pair : from_right >= 2 ? pair : 0); }
  };
  static ListBoxes ListBoxesOf(const Stage& st, const SettingRow& r, float x1) { return {x1, r.pad_glyphs ? st(120) : st(64), st(5), st(12), r.pad_glyphs}; }
  // The names of the columns, on the line of the section's name.
  void ListColumns(ImDrawList* d, const Stage& st, const std::vector<GfxRow>& rows, int first, ImVec2 a, float x1, float my) {
    const GfxRow* four = nullptr;
    const GfxRow* five = nullptr;
    for (size_t i = size_t(first); i < rows.size() && rows[i].section == rows[size_t(first)].section; ++i) {
      if (!four && !rows[i].row.slots.empty()) four = &rows[i];
      if (!five && rows[i].row.slots.size() == 5) five = &rows[i];
    }
    if (!four) return;
    const ListBoxes boxes = ListBoxesOf(st, four->row, x1);
    const auto name = [&](int from_right, const std::string& t, float room) { GfxTyped(d, st(11), boxes.Right(from_right) - boxes.w, my, kit::kGold, Sentence(t), room); };
    if (boxes.pad) return name(0, TR("CONTROLLER"), boxes.w);
    const float two = boxes.w * 2 + boxes.gap;
    name(1, TR("MOUSE"), two), name(3, TR("KEYBOARD"), two);
    if (five && !five->row.pad_glyphs) name(4, five->row.slot_header.empty() ? TR("CONTROLLER") : TR(five->row.slot_header.c_str()), boxes.w);
    (void)a;
  }
  // Unbinding (TekRantGaming, 31 December 2026: "The unbind button must be supported on keyboard and mouse and on controller"): the
  // chosen box with Delete, Backspace or X, any box with a right click or a click on its cross, and a box that waits with Esc held
  // or a controller's X. The game does nothing for an action without a key.
  static int ListBoxAt(const GfxRow& g, int cursor) { return g.row.pad_glyphs ? 0 : std::clamp(cursor, 0, int(g.row.slots.size()) - 1); }
  bool ListBound(const GfxRow& g) const { return !g.row.slots.empty() && !g.row.disabled && !g.row.slots[size_t(ListBoxAt(g, slot_cursor_))].empty(); }
  void ListUnbindWaiting() {  // the box that waits
    const std::string what = std::exchange(capture_, std::string());
    esc_held_since_ = -1;
    if (what.rfind("axis:", 0) == 0) {
      SetCvar(what.substr(5), "none");
    } else if (what.rfind("pad:", 0) == 0) {
      if (const int b = PadButtonOf(what.substr(4)); b >= 0) SetCvar(bf1943::RemapCvar(BindSet(), kPadButtonNames[b].first), "none");
    } else if (what.rfind("flight:", 0) == 0) {
      const int i = std::clamp(std::atoi(what.c_str() + 7), 0, kFlightCount - 1);
      for (const char* axis : {"bf_plane_mouse_x", "bf_plane_mouse_y"})
        if (Cvar(axis) == kFlightActions[i].axis) SetCvar(axis, "none");
    } else if (!what.empty()) {
      StoreBindSlot(what, capture_slot_, "");
    }
    REXLOG_INFO("BF settings: {} unbound", what);
  }
  void ListUnbind(const SettingRow& r, int box) {
    if (r.disabled || !r.slot_click || !capture_.empty() || box < 0 || box >= int(r.slots.size()) || r.slots[size_t(box)].empty()) return;
    r.slot_click(box);  // names the box, as for a press
    ListUnbindWaiting();
  }
  static bool ListDeletes() { return ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false); }

  // A binding: a click on a box, or A on the one that left and right are on, makes it wait for a press. True: it was clicked.
  bool ListSlots(ImDrawList* d, const Stage& st, const Input& in, const GfxRow& g, const std::vector<GfxRow>& rows, int at, ImVec2 r0, ImVec2 r1, float x0, float x1, bool sel, bool hover) {
    (void)rows;
    const kit::Fonts& f = kit::GetFonts();
    const SettingRow& r = g.row;
    const int n = int(r.slots.size());
    const ListBoxes boxes = ListBoxesOf(st, r, x1);
    const float my = (r0.y + r1.y) * 0.5f;
    const float first = boxes.Right(n - 1) - boxes.w;
    GfxText(d, f.ui, st(25), x0 + (sel ? st(2) : 0), my, sel ? kit::kInk : kit::glass::kInk, TR(g.Name()), first - x0 - st(12));
    bool clicked = false;
    for (int k = 0; k < n; ++k) {
      const float right = boxes.Right(n - 1 - k);
      const ImVec2 b0(right - boxes.w, r0.y + st(5)), b1(right, r1.y - st(5));
      const bool over = hover && ImGui::IsMouseHoveringRect(b0, b1), waiting = r.slot_capture == k, cursor = sel && (r.pad_glyphs || slot_cursor_ == k);
      d->AddRectFilled(b0, b1, waiting ? kit::kStamp : cursor || over ? kit::kPaperLight : kit::kPaperDim, st(3));
      d->AddRect(b0, b1, cursor ? kit::kStamp : kit::kBorder, st(3), 0, cursor ? st(2.2f) : 1.0f);
      const std::string& slot = r.slots[size_t(k)];
      const ImVec2 mid((b0.x + b1.x) * 0.5f, my);
      if (!r.pad_glyphs || waiting || slot.empty() || PadSlotGlyph(d, slot, mid, (b1.y - b0.y) * 0.8f) <= 0) {
        const bool clash = !waiting && ((r.slot_clash >> k) & 1u);
        const std::string label = waiting ? (capture_.rfind("axis:", 0) == 0 ? TR("MOVE A STICK...") : capture_.rfind("flight:", 0) == 0 ? TR("MOVE...") : TR("PRESS...")) : slot.empty() ? "-" : slot;
        const float size = NpFit(f.ui_bold, st(21), label, boxes.w - st(8)), w = kit::TextWidth(f.ui_bold, size, label);
        GfxText(d, f.ui_bold, size, mid.x - w * 0.5f, my, waiting ? kit::kCream : clash ? kit::kStamp : slot.empty() ? kit::kInkFaint : kit::kInk, label);
        if (clash) d->AddTriangleFilled(ImVec2(b1.x - st(11), b0.y), ImVec2(b1.x, b0.y), ImVec2(b1.x, b0.y + st(11)), kit::kStamp);
      }
      bool cross = false;
      if (over && !waiting && !slot.empty() && r.slot_click) {  // under the mouse: its cross
        const ImVec2 c(b1.x - st(8), b0.y + st(8));
        const float arm = st(3);
        cross = ImGui::IsMouseHoveringRect(ImVec2(b1.x - st(17), b0.y), ImVec2(b1.x, b0.y + st(17)));
        d->AddCircleFilled(c, st(7), cross ? kit::kStamp : kit::kInk, 20);
        d->AddLine(ImVec2(c.x - arm, c.y - arm), ImVec2(c.x + arm, c.y + arm), kit::kCream, st(1.6f));
        d->AddLine(ImVec2(c.x - arm, c.y + arm), ImVec2(c.x + arm, c.y - arm), kit::kCream, st(1.6f));
      }
      if (over && (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || (cross && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))) {
        ListUnbind(r, k);
        slot_cursor_ = k, clicked = true;
      } else if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && r.slot_click) {
        REXLOG_INFO("BF settings: {} / {} box {} waits for a press", gfx_look_->log, r.name, k + 1);
        r.slot_click(k);
        clicked = true;
      }
    }
    if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = true;
    if (sel && !r.disabled && at == row_ && gfx_open_.empty() && capture_.empty()) {
      if (r.nudge && (in.left || in.right)) {
        slot_cursor_ = std::clamp(slot_cursor_, 0, n - 1);  // the row before can have had more boxes
        if (r.pad_glyphs || slot_cursor_ + (in.left ? -1 : 1) < n) r.nudge(in.left ? -1 : 1);
      }
      if (r.activate && in.accept) {
        REXLOG_INFO("BF settings: {} / {} box {} waits for a press", gfx_look_->log, r.name, r.pad_glyphs ? 1 : std::clamp(slot_cursor_, 0, n - 1) + 1);
        r.activate();
      }
    }
    return clicked;
  }
  // Whose keys the rows below are: the choices beside each other, left and right or a click take one at once. True: it was clicked.
  bool ListTabs(ImDrawList* d, const Stage& st, const Input& in, const GfxRow& g, ImVec2 r0, ImVec2 r1, bool sel, bool live) {
    const kit::Fonts& f = kit::GetFonts();
    const int n = int(g.row.options.size());
    const float x0 = r0.x + st(18), x1 = r1.x - st(18), gap = st(7), w = (x1 - x0 - gap * float(n - 1)) / float(std::max(1, n));
    int take = -1;
    for (int i = 0; i < n; ++i) {
      const ImVec2 b0(x0 + float(i) * (w + gap), r0.y + st(8)), b1(b0.x + w, r1.y - st(8));
      const bool on = i == g.row.index, over = live && ImGui::IsMouseHoveringRect(b0, b1);
      if (on || over) d->AddRectFilled(b0, b1, on ? kit::kGreen : sel ? kit::kPaperLight : IM_COL32(241, 234, 211, 26), st(3));
      d->AddRect(b0, b1, on && sel ? kit::kStamp : on ? kit::kGreen : sel ? kit::kRule : IM_COL32(241, 234, 211, 60), st(3), 0, on && sel ? st(2.2f) : st(1.2f));
      const std::string name = TR(g.row.options[size_t(i)]);
      const float size = NpFit(f.ui_bold, st(22.5f), name, w - st(12)), tw = kit::TextWidth(f.ui_bold, size, name);
      GfxText(d, f.ui_bold, size, (b0.x + b1.x - tw) * 0.5f, (b0.y + b1.y) * 0.5f, on ? kit::kCream : sel ? kit::kInk : kit::glass::kInk, name);
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) take = i;
    }
    const bool clicked = take >= 0;
    if (sel && take < 0 && (in.left || in.right)) take = std::clamp(g.row.index + (in.left ? -1 : 1), 0, n - 1);
    if (take >= 0 && take != g.row.index) GfxChoose(g, take);
    return clicked;
  }

  // What the row changes, drawn at its size, in the place of the paper's picture: the crosshairs, the minimap or the colours.
  // The parts are the game's own, out of the player's files (shader_prep.cpp ExtractMenuArt).
  bool ListPreview(ImDrawList* d, const Stage& st, const SettingRow& r, ImVec2 a, ImVec2 b) {
    if (r.preview < 1 || r.preview > 3) return false;
    d->AddRectFilled(a, b, IM_COL32(38, 44, 36, 255));
    const fs::path art = UserDir() / "cache" / "extracted" / "menu";
    const float third = (b.x - a.x) / 3, cy = (a.y + b.y) * 0.5f - st(8);
    const auto mid = [&](int k) { return ImVec2(a.x + third * (float(k) + 0.5f), cy); };
    const auto part = [&](const char* file, ImVec2 c, float scale, ImU32 tint, int quarter = -1) {
      ImVec2 u0, u1;
      int w = 0, h = 0;
      if (!kit::ImageFileUv(art / file, u0, u1, w, h) || w < 1 || h < 1) return false;
      const float pw = float(w) * st.u * scale, ph = float(h) * st.u * scale;
      const bool right = quarter >= 0 && (quarter & 1), low = quarter >= 0 && (quarter & 2);
      const ImVec2 p = quarter < 0 ? ImVec2(c.x - pw * 0.5f, c.y - ph * 0.5f) : ImVec2(right ? c.x : c.x - pw, low ? c.y : c.y - ph);
      if (right) std::swap(u0.x, u1.x);
      if (low) std::swap(u0.y, u1.y);
      d->AddImage(ImGui::GetIO().Fonts->TexRef, p, ImVec2(p.x + pw, p.y + ph), u0, u1, tint);
      return true;
    };
    const auto name = [&](int k, const std::string& t, bool on) {
      const std::string s = Sentence(t);
      const float size = NpFit(kit::GetFonts().typed, st(13), s, third - st(8)), w = kit::TextWidth(kit::GetFonts().typed, size, s);
      kit::PixelText(d, kit::GetFonts().typed, size, ImVec2(mid(k).x - w * 0.5f, b.y - st(24)), on ? kit::kCream : kit::kKhakiDim, s.c_str());
    };
    constexpr ImU32 kWhite = IM_COL32(255, 255, 255, 255);
    if (r.preview == 1) {
      const float scale = 0.5f * r.val / 100;
      part("xhair_68.png", mid(0), scale, kWhite);
      part("xhair_61.png", mid(1), scale, kWhite), part("xhair_58.png", mid(1), scale, kWhite);
      for (int q = 0; q < 4; ++q) part("xhair_105.png", mid(2), scale, kWhite, q);
      part("xhair_58.png", mid(2), scale, kWhite);
      name(0, TR("ON FOOT"), true), name(1, TR("TURRET"), true), name(2, TR("PLANE"), true);
    } else if (r.preview == 2) {
      static constexpr const char* kSizes[] = {N_("SMALL"), N_("MEDIUM"), N_("LARGE")};
      for (int k = 0; k < 3; ++k) {
        const bool on = r.index == k;
        const float scale = 0.27f * (0.75f + 0.25f * float(k));
        part("minimap_ring.png", mid(k), scale * 0.86f, on ? IM_COL32(58, 92, 120, 255) : IM_COL32(48, 62, 72, 200));
        if (!part("compass.png", mid(k), scale, on ? kWhite : IM_COL32(255, 255, 255, 120))) d->AddCircle(mid(k), st(30) * scale / 0.27f, on ? kWhite : kit::kKhakiDim, 40, st(1.2f));
        name(k, TR(kSizes[k]), on);
      }
    } else {
      static constexpr const char* kRoles[] = {N_("FRIENDLY"), N_("ENEMY"), N_("SQUAD")};
      kit::KeepColours keep(d);
      const int vision = std::clamp(r.index, 0, int(cv::kVisionCount) - 1);
      for (int k = 0; k < 3; ++k) {
        const uint32_t rgb = vision == 0 ? cv::kGameColours[k].rgb : cv::kPalettes[vision][k].rgb;
        const ImU32 col = IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255);
        const ImVec2 c = mid(k), f0(c.x - st(30), c.y - st(20)), f1(c.x - st(3), c.y + st(1));
        d->AddLine(f0, ImVec2(f0.x, c.y + st(22)), kWhite, st(1.6f));
        d->AddRectFilled(f0, f1, col), d->AddRect(f0, f1, IM_COL32(12, 16, 20, 255));
        const ImVec2 t0(c.x + st(19), c.y - st(16)), t1(c.x + st(8), c.y + st(12)), t2(c.x + st(30), c.y + st(12));
        d->AddTriangleFilled(t0, t1, t2, col), d->AddTriangle(t0, t1, t2, IM_COL32(12, 16, 20, 255), st(1.3f));
        name(k, TR(kRoles[k]), true);
      }
    }
    return true;
  }

  // The paper: what the chosen row is. For the controls the device stands on it, with the row's keys or buttons lit.
  void ListPaper(ImDrawList* d, const Stage& st, const GfxRow& g, ImVec2 a, ImVec2 b) {
    const kit::Fonts& f = kit::GetFonts();
    GfxSheet(d, st, a, b);
    const float x = a.x + st(19), x1 = b.x - st(19), wrap = x1 - x;
    float y = a.y + st(150);
    if (g.device >= 0) {
      SettingRow lit_row = g.row;
      lit_row.slot_cursor = g.row.slots.empty() ? -1 : g.row.pad_glyphs ? 0 : std::clamp(slot_cursor_, 0, int(g.row.slots.size()) - 1);
      const DeviceLit lit = LitOf(g.device, lit_row);
      const ImVec2 at(x, a.y + st(16));
      if (g.device == 0) {
        y = at.y + KeyboardMouseArt(d, at, wrap, lit);
      } else if (const float h = PadPicture(d, at, wrap, st(200), lit); h > 0) {
        y = at.y + h;
      } else {
        const float s = wrap / 600 * 0.95f;
        PadArt(d, ImVec2(x + (wrap - 600 * s) * 0.5f, at.y - 30 * s), s, lit), y = at.y + 380 * s;
      }
    } else if (!ListPreview(d, st, g.row, a, ImVec2(b.x, y)) && size_t(g.section) < gfx_look_->pictures.size()) {
      PanelPicture(d, a, ImVec2(b.x, y), gfx_look_->pictures[size_t(g.section)]);
    }
    y += st(16);
    const std::string name = TR(g.Name()), say = ListText(g);
    const std::string more = g.more == say ? std::string() : g.more;
    const float cap = PanelCap(kit::GameFont::kHeadline, st(19), Upper(name), wrap);
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x, y), kit::kInk, Upper(name));
    y += st(19) + st(13);
    const bool changes = g.row.choose || g.row.slider || !g.row.slots.empty(), differs = g.Changed();
    const float foot = b.y - st(16), end = foot - (changes ? st(20) : 0) - (differs ? st(24) : 0);
    float s1 = st(23.5f), s2 = st(22);  // smaller where a language needs more room
    const auto height = [&] { return kit::WrappedHeight(f.ui, s1, say, wrap) + (more.empty() ? 0 : st(5) + kit::WrappedHeight(f.ui, s2, more, wrap)); };
    while (y + height() > end - st(6) && s1 > st(12)) s1 *= 0.96f, s2 *= 0.96f;
    y += kit::Wrapped(d, f.ui, s1, ImVec2(x, y), kit::kInk, say, wrap) + st(5);
    if (!more.empty()) kit::Wrapped(d, f.ui, s2, ImVec2(x, y), g.row.disabled || g.row.slot_clash ? kit::paper::kRed : kit::paper::kInk2, more, wrap);
    if (!changes) return;
    if (differs) GfxText(d, f.ui, st(20), x, foot - st(28), kit::paper::kInk2, TRF("Default: {}", g.as_shown), wrap);
    const bool later = !g.row.start_key.empty() && (g.row.start_key.rfind("cvar.bf_temporal", 0) != 0 || bf::reborn::upscaler_back().next_start.load());
    const ImU32 col = later ? kit::paper::kRed : kit::paper::kGreen;
    if (!later) GfxTick(d, ImVec2(x + st(6), foot - st(4)), st(5.5f), col);
    GfxText(d, f.ui, st(19), later ? x : x + st(18), foot - st(4), col, later ? TR("Applies after a restart") : TR("Applies at once"), wrap - st(18));
  }

  // Under the marks of the controls: both devices, a click goes to the other one. The one that was clicked, or -1.
  int ListDevices(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b) {
    const kit::Fonts& f = kit::GetFonts();
    const float x = a.x + st(18), x1 = b.x - st(18), top = b.y - st(86);
    PanelRule(d, st, a.x + 1, b.x - 1, top);
    GfxTyped(d, st(12.5f), x, top + st(18), kit::kGold, Sentence(TR("YOUR DEVICES")), x1 - x);
    int clicked = -1;
    for (int k = 0; k < 2; ++k) {
      const float my = top + st(42) + float(k) * st(24);
      const ImVec2 r0(a.x + 1, my - st(12)), r1(b.x - 1, my + st(12));
      const bool on = ctl_device_ == k, over = !on && ImGui::IsMouseHoveringRect(r0, r1);
      if (over) d->AddRectFilled(r0, r1, IM_COL32(241, 234, 211, 22));
      if (on) GfxTick(d, ImVec2(x + st(5), my), st(5.5f), kit::glass::kGreen);
      GfxText(d, f.ui, st(21), x + st(17), my, on || over ? kit::glass::kInk : kit::glass::kInk2, k ? TR("Controller") : TR("Keyboard and mouse"), x1 - x - st(17));
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = k;
    }
    return clicked;
  }

  // The field that the search is typed into, in the place of the other pages' names. True: it was clicked.
  bool ListField(ImDrawList* d, const Stage& st, ImVec2 a, ImVec2 b) {
    const kit::Fonts& f = kit::GetFonts();
    const bool lit = settings_typing_ || osk_.open, over = ImGui::IsMouseHoveringRect(a, b);
    const float my = (a.y + b.y) * 0.5f;
    d->AddRectFilled(a, b, lit || over ? IM_COL32(40, 43, 30, 225) : IM_COL32(27, 29, 21, 205), st(4));
    d->AddRect(a, b, lit ? kit::glass::kAccent : kit::glass::kPlateEdge, st(4), 0, lit ? st(2) : 1.0f);
    const ImVec2 c(a.x + st(18), my - st(1));
    d->AddCircle(c, st(5), kit::glass::kInk2, 16, st(1.6f)), d->AddLine(ImVec2(c.x + st(3.6f), c.y + st(3.6f)), ImVec2(c.x + st(8), c.y + st(8)), kit::glass::kInk2, st(1.8f));
    const float x = a.x + st(36), room = b.x - x - st(14);
    float w = 0;
    if (!settings_search_.empty()) w = GfxText(d, f.ui, st(24), x, my, kit::glass::kInk, settings_search_, room);
    else if (!lit) GfxText(d, f.ui, st(24), x, my, kit::glass::kInk3, TR("Search settings"), room);
    if (lit && std::fmod(ImGui::GetTime(), 1.0) < 0.6) d->AddRectFilled(ImVec2(x + w + st(2), a.y + st(7)), ImVec2(x + w + st(3.5f), b.y - st(7)), kit::glass::kInk);
    return over && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }

  // At the top right: how many rows are not as Reborn comes.
  void ListBadge(ImDrawList* d, const Stage& st, int changed) {
    GfxBadge(d, st, changed == 0 ? std::string(TR("Default settings")) : changed == 1 ? std::string(TR("1 setting changed")) : TRF("{} settings changed", changed), changed == 0);
  }
  static int ListChanged(const std::vector<GfxRow>& rows) {
    return int(std::count_if(rows.begin(), rows.end(), [](const GfxRow& g) { return g.Can() && g.Changed(); }));
  }
  // The rows as they stand, and once Restore defaults was said yes to, each back to how it comes.
  std::vector<GfxRow> ListReady(int tab, int device) {
    std::vector<GfxRow> rows = ListRows(tab, device);
    ListAsItComes(rows, tab, device);
    if (std::exchange(list_restore_, false)) {
      for (const GfxRow& g : rows) ListBack(g);
      rows = ListRows(tab, device), ListAsItComes(rows, tab, device);
    }
    return rows;
  }
  // A binding that waits for a press takes all input. A key's can be left with B too, and unbound with X: with a controller alone
  // there is no Esc. Esc itself is CaptureBind's: let go at once it keeps what the box has, held it unbinds. (Until 31 December 2026
  // Esc was taken for B here, so that holding it never unbound anything and went on to leave the page.)
  void ListWaits(Input& in) {
    const bool keys = !capture_.empty() && capture_.rfind("pad:", 0) != 0 && capture_.rfind("axis:", 0) != 0;
    if (keys && in.x) {
      ListUnbindWaiting(), in = {};
      return;
    }
    if (keys && in.back && !ImGui::IsKeyDown(ImGuiKey_Escape)) {
      REXLOG_INFO("BF settings: {} kept (B)", capture_);
      capture_.clear(), in = {};
      return;
    }
    // A press of the mouse on the prompts is theirs and never the binding.
    if (!capture_.empty() && ImGui::IsMouseHoveringRect(list_bar_a_, list_bar_b_, false) &&
        (ImGui::IsMouseDown(ImGuiMouseButton_Left) || ImGui::IsMouseReleased(ImGuiMouseButton_Left))) {
      in = {};
      return;
    }
    CaptureKeyInto(in);
  }
  ImVec2 list_bar_a_{0, 0}, list_bar_b_{0, 0};  // where the prompts stood while a binding waited
  std::vector<Cue> ListWaitCues() const {
    const bool pad = capture_.rfind("pad:", 0) == 0 || capture_.rfind("axis:", 0) == 0;
    if (device_ == Device::kPad && pad) return {};  // any of its buttons would be the binding
    if (device_ == Device::kPad) return {{kit::Button::kX, TR("UNBIND")}, {kit::Button::kB, Upper(TR("Cancel"))}};
    return {{kit::Button::kX, TR("HOLD TO UNBIND"), "Esc"}, {kit::Button::kB, Upper(TR("Cancel")), "Esc"}};
  }
  // The prompts at the foot of the page. While a binding waits, a click on one is for that binding.
  void ListPrompts(ImDrawList* d, const Stage& st, const std::vector<Cue>& cues, Input& in, float size) {
    const bool waits = !capture_.empty();
    Input own;
    const float w = Prompts(d, st, st.P(43, 662), cues, waits ? own : in, size);
    list_bar_a_ = st.P(43, 650), list_bar_b_ = ImVec2(list_bar_a_.x + w, st.P(0, 700).y);
    if (!waits) return;
    if (own.x) ListUnbindWaiting();
    else if (own.back) capture_.clear();
  }
  void ListFresh() { gfx_open_.clear(), gfx_scroll_ = scroll_, gfx_by_wheel_ = false, list_as_at_ = -100, slot_cursor_ = 0; }
  // What A does on a row.
  std::string ListVerb(const GfxRow& g) const {
    if (!g.row.slots.empty()) return TR("BIND");
    if (g.Opens()) return TR("SHOW OPTIONS");
    return g.row.activate && g.row.name != "Name" && g.Shown().size() < 14 ? Upper(g.Shown()) : std::string(TR("CHANGE"));
  }

  // ---- the page
  const char* ListPageName(bool search) const {
    static constexpr const char* kNames[] = {"", "", "audio settings", "controls settings", "gameplay settings", "accessibility settings", "diagnostics settings"};
    return search ? "settings search" : tab_ != kTabControls ? kNames[tab_] : ctl_device_ < 0 ? "controls choice" : ctl_device_ ? "controller settings" : "keyboard settings";
  }
  void ListTypes(ImGuiIO& io, Input& in) {
    for (int i = 0; i < io.InputQueueCharacters.Size; ++i)
      if (const ImWchar c = io.InputQueueCharacters[i]; c >= 32 && c < 127 && settings_search_.size() < 40) settings_search_ += char(c);
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !settings_search_.empty()) settings_search_.pop_back();
    if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) || in.back) settings_typing_ = false, in.back = false;
    in.x = in.y = in.start = in.view = in.prev_tab = in.next_tab = in.left = in.right = in.accept = in.page_up = in.page_down = false;
  }

  void ListSettingsPage(ImDrawList* d, ImGuiIO& io, Input in, bool search) {
    UpdateTick();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    tab_ = std::clamp(tab_, int(kTabGraphics), int(kTabCount) - 1);
    if (search || tab_ != kTabControls) ctl_device_ = -1, ctl_fresh_ = true;
    if (const char* const name = ListPageName(search); logged_page_ != name) {
      ListFresh();
      NotePage(name);
    }
    if (!io.MouseDown[0]) slider_drag_ = -1;
#if defined(BF_DEV_TOOLS)
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
      REXLOG_INFO("BF settings: click at stage {:.0f} {:.0f}", (io.MousePos.x - st.ox) / st.u, (io.MousePos.y - st.oy) / st.u);
#endif
    struct Buttons {
      bool& on;
      ~Buttons() { on = false; }
    } buttons{controls_buttons_};
    controls_buttons_ = true;
    const bool waited = !capture_.empty();  // the press that a binding waited for is no click on the page
    ListWaits(in);
    Input ask_in, keys_in;
    const bool asks = restart_ask_ || gfx_defaults_ask_ || GfxKeepAsks();
    if (asks) std::swap(ask_in, in);
    if (osk_.open) std::swap(keys_in, in);
    const bool live = !asks && !waited && !osk_.open;
    const std::string typed = settings_search_;
    if (settings_typing_) ListTypes(io, in);
    const bool choice = !search && tab_ == kTabControls && ctl_device_ < 0;
    gfx_look_ = search ? &ListSearchLook() : &ListOf(tab_, ctl_device_).look;

    // ---- the rows, and where one is
    std::vector<GfxRow> rows;
    if (search) rows = ListFound();
    else if (!choice) rows = ListReady(tab_, ctl_device_);
    const int count = int(rows.size());
    if (!choice) GfxMove(in, rows);
    static const GfxRow none_row;
    const GfxRow& now = rows.empty() || choice ? none_row : rows[size_t(row_)];
    const int changed = ListChanged(rows);

    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    const bool restart = RestartPending(), open = !gfx_open_.empty();

    // ---- the prompts (first: a click on one is that button's press for the rest of the frame)
    std::vector<Cue> cues;
    if (osk_.open) {
      cues = OskCues();
    } else if (!capture_.empty()) {
      cues = ListWaitCues();
    } else if (open) {
      cues = {{kit::Button::kA, TR("CHOOSE")}, {kit::Button::kB, TR("CLOSE")}};
    } else {
      if (choice) cues.push_back({kit::Button::kA, TR("OPEN")});
      else if (now.Can() && !now.tabs) cues.push_back({kit::Button::kA, ListVerb(now)});
      cues.push_back({kit::Button::kY, TR("SEARCH")});
      if (ListBound(now)) cues.push_back({kit::Button::kX, TR("UNBIND"), "Del"});
      else if (now.Can() && now.Changed()) cues.push_back({kit::Button::kX, GfxBackTo(now.as_shown)});
      if (restart) cues.push_back({kit::Button::kStart, TR("RESTART TO APPLY"), "P", true});
      cues.push_back({kit::Button::kB, search ? TR("CLEAR SEARCH") : TR("BACK")});
    }
    Input none;
    float ps = 15;
    while (ps > 9 && PromptsWidth(st, cues, ps) > st(kit::WatermarkOn() ? 880.0f : 1000.0f)) ps -= 0.5f;
    ListPrompts(d, st, cues, osk_.open ? keys_in : live ? in : none, ps);
    MenuFoot(d, st);
    if (!live) in = {};

    // ---- the name of the page, the other pages or the search's field, and how much is changed
    const std::string title = Upper(search ? TR("SEARCH") : choice || tab_ != kTabControls ? TR(kTabNames[tab_]) : ctl_device_ ? TR("CONTROLLER") : TR("KEYBOARD & MOUSE"));
    const float cap = PanelCap(kit::GameFont::kHeadline, st(27), title, st(226));
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(st.P(43, 0).x, st.P(0, 108).y - cap * 0.5f), kit::kCream, title);
    if (!search && !choice) ListBadge(d, st, changed);
    int page = -1;
    bool field = false;
    if (search) field = ListField(d, st, st.P(288, 89), st.P(881, 127)) && live;
    else page = GfxPages(d, st, in, live && !open);

    // ---- the parts
    const float y0 = 141, y1 = 648;
    if (choice) {
      ControlsChoice(d, io, st, in, st.P(43, y0), st.P(1237, y1));
      if (ctl_device_ >= 0) gfx_scroll_ = 0;
    } else {
      int here = now.section, other = -1;
      if (count) {
        GfxList(d, io, st, in, rows, st.P(288, y0), st.P(881, y1), live, std::string(), std::string(), here);
      } else {
        ScenePanel(d, st.P(288, y0), st.P(881, y1), st.u, 214);
        kit::Wrapped(d, f.ui, st(24), st.P(310, y0 + 22), kit::glass::kInk2,
                     settings_search_.empty() ? std::string(TR("Type a word, for example mouse, volume or shadow."))
                                              : TRF("No setting matches \"{}\". Try another word.", settings_search_), st(540));
      }
      const int mark = GfxMarkList(d, st, st.P(43, y0), st.P(277, y1), count ? here : -1, rows, !search && tab_ == kTabControls ? st(86) : 0);
      if (!search && tab_ == kTabControls) other = ListDevices(d, st, st.P(43, y0), st.P(277, y1));
      if (mark >= 0 && live) GfxJump(rows, mark);
      if (count) ListPaper(d, st, rows[size_t(std::clamp(row_, 0, count - 1))], st.P(892, y0), st.P(1237, y1));
      else GfxSheet(d, st, st.P(892, y0), st.P(1237, y1));
      if (other >= 0 && live) {
        ctl_device_ = other, row_ = 0, scroll_ = 0, capture_.clear();
        return;
      }
    }
    if (osk_.open) OskDraw(d, io, st, keys_in, settings_search_, 40, TR("Search settings"));
    if (settings_search_ != typed) row_ = 0, scroll_ = 0, gfx_open_.clear();

    // ---- what the other buttons do
    if (asks) {
      GfxQuestions(d, io, st, ask_in);
      return;
    }
    if (!live) return;
    const bool keys = (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F, false)) || (!settings_typing_ && ImGui::IsKeyPressed(ImGuiKey_Slash, false));
    if (keys || field || (in.y && device_ == Device::kKeyboard)) {
      settings_typing_ = true;
      if (!search) row_ = 0, scroll_ = 0;
    } else if (in.y) {
      OpenKeys();
      if (!search) row_ = 0, scroll_ = 0;
    } else if (settings_typing_) {
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) settings_typing_ = false;
    } else if (edit || in.view) {
      BeginAccount(false);
    } else if (ListBound(now) && (in.x || ListDeletes())) {
      ListUnbind(now.row, ListBoxAt(now, slot_cursor_));
    } else if (in.x) {
      ListBack(now);
    } else if (in.start && restart) {
      if (!InMatch()) return RestartForSettings("Settings");
      restart_ask_ = true, popup_row_ = 1;
    } else if (in.start && InPause()) {
      ClosePause("Start");
    } else if (page >= 0) {
      tab_ = page, row_ = 0, scroll_ = 0, ctl_device_ = -1, ctl_fresh_ = true, capture_.clear();
    } else if (in.back && search) {
      settings_search_.clear(), row_ = 0, scroll_ = 0;
    } else if (in.back && !choice && tab_ == kTabControls) {
      REXLOG_INFO("BF settings: CONTROLS / back to the choice");
      row_ = ctl_device_, ctl_device_ = -1, scroll_ = 0, capture_.clear();
    } else if (in.back) {
      BackFromSettings();
    }
  }
