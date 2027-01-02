  // ---- The pause menu's map (TekRantGaming, 13 Nov 2026: "the current pause menu doesn't have a map which makes
  // bombers hard to use"). The level's own map picture (the one the game's minimap and deploy screen draw: 1024 x
  // 1024 over 2048 m, +x to the left and +z up; shader_prep.cpp cuts it into cache\extracted\minimap), with:
  //   - the capture points as their lettered flags, each in its owner's colour (capture_points.h); the game's plain
  //     flags with Enhancements > Lettered flags off;
  //   - the icons the game's own minimap draws at this moment (the vehicles and the bases: what the player may see
  //     and nothing more), from the game's icon atlas;
  //   - the other players (0.4.1): every team mate, and an enemy while the game shows him (map_players.cpp), also
  //     where the game draws no minimap (a bomber view);
  //   - the player: an arrow where the rendered camera is, pointing where it looks (in an air raid that is the
  //     bombers' sight, so the arrow is the bombers).
  // X, or a click on the map, changes between the island and the whole battle with the carriers.
  // The map is turned as the game's own big maps are (its deploy screen's and its pause screen's: the HUD's minimap
  // states Spawn and Overview in hud_root_cq have CameraRotation -27): the level seen from above with +x to the right
  // and a little up, +z down and a little to the right. So a player finds the points where the deploy screen has them.
  // The whole battle first (TekRantGaming, 18 Nov 2026: the island view cut Wake Island's ends off: "The minimap's
  // needing to show the full map properly"); X or a click shows the island. Each pause opens on it (ShowPause).
  bool pause_map_wide_ = true;
  // A soldier's facing from his transform's third row: this way round (map_players.cpp; checked against the camera).
  static constexpr float kFacing = 1.0f;

  void PauseMap(ImDrawList* d, ImGuiIO& io, const Stage& st, const Input& in, bool has_input, const ImVec2* box = nullptr,
               bool paper = true) {
    const std::vector<CapturePoint> points = CapturePoints();
    if (points.empty()) return;  // no level's world yet, or one without capture points
    const kit::Fonts& f = kit::GetFonts();
    // Ours: Air Superiority shows the whole of its picture and upright: its carriers lie in the picture's corners. An island
    // with that mode (bf/reborn/air_levels.h) also opens files of the island it is made from, so the level loaded last names it.
    // Large Conquest and the Isle of Arran fill their whole picture too.
    const bool on_island = bf::reborn::air_levels::of_folder(LastLevelFolder()) != nullptr || bf::reborn::large_conquest::is_folder(LastLevelFolder()) || bf::reborn::arran::way_of(LastLevelFolder());
    // Rush's sea map has a picture of its own as well, upright as on its deploy screen; the map shows what of it is fought over.
    const bool own_sea = bf::reborn::rush::own_sea(LastLevelFolder());
    const std::string folder = on_island || own_sea ? LastLevelFolder() : LoadedLevelFolder();
    const bool air = on_island || folder == "coral_sea";
    const ImVec2 a = box ? box[0] : st.P(436, 120), b = box ? box[1] : st.P(788, 534);  // box: the pause page's own
    if (paper) kit::PaperArt(d, a, b);  // not on the pause's map page, whose card is drawn under it
    // 0.4.2: the pause page's map is 4:3 (ar: its width over its height); the older square one is 1.
    const float x0 = a.x + st(8), x1 = b.x - st(8), ar = box ? 4.0f / 3.0f : 1.0f, side = (x1 - x0) / ar;
    float y = a.y + st(9);
    // The map's own axes (metres to the right and down), from the world's x and z, and back.
    const bool upright = air || own_sea;
    const float kCos = upright ? 1.0f : std::cos(27.0f * 3.14159265f / 180.0f), kSin = upright ? 0.0f : std::sin(27.0f * 3.14159265f / 180.0f);
    auto turned = [kCos, kSin](float wx, float wz) { return ImVec2(wx * kCos + wz * kSin, -wx * kSin + wz * kCos); };
    auto world = [kCos, kSin](ImVec2 m) { return ImVec2(m.x * kCos - m.y * kSin, m.x * kSin + m.y * kCos); };
    // What the map shows now: the points a team can take, or every point (the carriers and bases too).
    float lx0 = 1e9f, lx1 = -1e9f, ly0 = 1e9f, ly1 = -1e9f, ax0 = 1e9f, ax1 = -1e9f, ay0 = 1e9f, ay1 = -1e9f;
    int lettered = 0;
    for (const CapturePoint& p : points) {
      const ImVec2 m = turned(p.x, p.z);
      ax0 = std::min(ax0, m.x), ax1 = std::max(ax1, m.x), ay0 = std::min(ay0, m.y), ay1 = std::max(ay1, m.y);
      if (p.letter < 0) continue;
      lx0 = std::min(lx0, m.x), lx1 = std::max(lx1, m.x), ly0 = std::min(ly0, m.y), ly1 = std::max(ly1, m.y);
      ++lettered;
    }
    // Ours: Rush. The closer view is the base that is fought for: its two stations and the ground around them.
    namespace rush = bf::reborn::rush;
    const rush::View rushed = rush::on() ? rush::view() : rush::View{};
    if (rushed.fresh()) {
      const rush::Base& now = rushed.plan->bases[size_t(std::min(rushed.state.base, int(rushed.plan->bases.size()) - 1))];
      lettered = 0, lx0 = ly0 = 1e9f, lx1 = ly1 = -1e9f;
      for (const rush::Spot& s : {now.station[0], now.station[1], now.attack[0], now.defend[0]}) {
        const ImVec2 m = turned(s.x, s.z);
        lx0 = std::min(lx0, m.x), lx1 = std::max(lx1, m.x), ly0 = std::min(ly0, m.y), ly1 = std::max(ly1, m.y);
        ++lettered;
      }
    }
    const bool can_zoom = lettered >= 2 && lettered < int(points.size());
    const bool wide = pause_map_wide_ || lettered < 2;
    const float cx = air ? 0.0f : wide ? (ax0 + ax1) * 0.5f : (lx0 + lx1) * 0.5f, cy = air ? 0.0f : wide ? (ay0 + ay1) * 0.5f : (ly0 + ly1) * 0.5f;
    // half: half the view's height in metres (its width is ar times that)
    float half = wide ? std::max((ax1 - ax0) / ar, ay1 - ay0) * 0.5f + 130.0f : std::max((lx1 - lx0) / ar, ly1 - ly0) * 0.5f + (rushed.fresh() ? 90.0f : 280.0f);  // the island whole, past its outer flags
    half = air ? 1024.0f : std::clamp(half, 220.0f, 1024.0f);
    // Never past the picture (it covers 1024 m each way from the level's middle): the view is drawn in from its
    // edge until its four corners are on the picture. What is then outside stays at the map's edge (below).
    for (int i = 0; i < 60 && !air; ++i) {
      float reach = 0;
      for (const ImVec2 corner : {ImVec2(-half * ar, -half), ImVec2(half * ar, -half), ImVec2(half * ar, half), ImVec2(-half * ar, half)}) {
        const ImVec2 w = world(ImVec2(cx + corner.x, cy + corner.y));
        reach = std::max(reach, std::max(std::fabs(w.x), std::fabs(w.y)));
      }
      if (reach <= 1022.0f || half <= 150.0f) break;
      half *= 0.97f;
    }
    // ---- the head: what the map shows, and the button that changes it
    kit::Spaced(d, f.typed, st(10), ImVec2(x0 + st(2), y), kit::kInkSection,
                wide != rushed.fresh() ? (wide ? TR("MAP \xC2\xB7 THE WHOLE BATTLE") : TR("MAP \xC2\xB7 THE BASE")) : TR("MAP \xC2\xB7 THE ISLAND"), st(2));
    if (can_zoom) {
      const std::string hint = wide != rushed.fresh() ? TR("THE ISLAND") : wide ? TR("THE BASE") : TR("THE WHOLE BATTLE");
      const float tw = kit::SpacedWidth(f.typed, st(9.5f), hint, st(1.5f));
      const float gw = kit::Glyph(d, PromptStyle(), kit::Button::kX, KeyFor(kit::Button::kX), ImVec2(0, 0), st(14), false);
      const float gx = x1 - st(2) - tw - st(6) - gw;
      kit::Glyph(d, PromptStyle(), kit::Button::kX, KeyFor(kit::Button::kX), ImVec2(gx, y + st(4)), st(14));
      kit::Spaced(d, f.typed, st(9.5f), ImVec2(gx + gw + st(6), y), kit::kInkSection, hint, st(1.5f));
    }
    y += st(17);
    const ImVec2 m0(x0, y), m1(x1, y + side);
    const float scale = side / (2.0f * half);
    auto to_screen = [&](float wx, float wz) {
      const ImVec2 m = turned(wx, wz);
      return ImVec2(m0.x + (m.x - cx + half * ar) * scale, m0.y + (m.y - cy + half) * scale);
    };
    // A mark outside the view stays at the map's edge, as the game's minimap keeps its flags at its rim.
    auto kept = [&](ImVec2 c, float margin) {
      return ImVec2(std::clamp(c.x, m0.x + margin, m1.x - margin), std::clamp(c.y, m0.y + margin, m1.y - margin));
    };
    // ---- the picture (the sea's own blue until it is in the cache). A level variant or custom map (Wake Island Frozen,
    // the map editor's) has no picture of its own: its base level's, as it is (MapPictureFolder; asked once a level).
    const fs::path dir = UserDir() / "cache" / "extracted" / "minimap";
    static std::string picture_of, picture_folder;
    if (folder != picture_of) {
      picture_of = folder, picture_folder = folder.empty() ? std::string() : MapPictureFolder(folder);
      if (picture_folder != folder) REXLOG_INFO("BF pause map: {} shows {}'s map picture", folder, picture_folder);
    }
    d->AddRectFilled(m0, m1, air ? IM_COL32(14, 27, 43, 255) : IM_COL32(27, 49, 74, 255));  // (ours: the picture's own edge)
    const float across = air ? half : half * ar, px0 = m0.x + (half * ar - across) * scale, px1 = m1.x - (half * ar - across) * scale;
    ImVec2 uv0, uv1;
    int pw = 0, ph = 0;
    if (!picture_folder.empty() && kit::ImageFileUv(dir / (picture_folder + ".png"), uv0, uv1, pw, ph) && pw > 1 && ph > 1) {
      const float eu = 0.5f / float(pw), ev = 0.5f / float(ph);  // never the atlas's neighbour at the picture's edge
      // The picture has the world's +x to its left and +z up, 2048 m across: each corner of the map's square, in the
      // world, is a place in it.
      auto at = [&](float mx, float my) {
        const ImVec2 w = world(ImVec2(cx + mx, cy + my));
        const float u = 0.5f - w.x / 2048.0f, v = 0.5f - w.y / 2048.0f;
        return ImVec2(uv0.x + (uv1.x - uv0.x) * std::clamp(u, eu, 1.0f - eu), uv0.y + (uv1.y - uv0.y) * std::clamp(v, ev, 1.0f - ev));
      };
      d->AddImageQuad(io.Fonts->TexRef, ImVec2(px0, m0.y), ImVec2(px1, m0.y), ImVec2(px1, m1.y), ImVec2(px0, m1.y), at(-across, -half), at(across, -half),
                      at(across, half), at(-across, half));
    }
    d->PushClipRect(m0, m1, true);
    // Ours: Rush. What this side may not enter now lies in the dark, as on the game's own maps.
    if (const rush::Ring* ring = rush::own_ground(rushed, comms::Team())) {
      std::vector<ImVec2> edge;
      for (const rush::Point2& p : *ring) edge.push_back(to_screen(p.x, p.z));
      rush::ShadeOutside(d, m0, m1, edge, std::max(1.0f, st(1.4f)));
    }
    // ---- the game's own map icons, then the capture points' flags over them
    ImVec2 iuv0, iuv1;
    int iw = 0, ih = 0;
    const bool icons = kit::ImageFileUv(dir / MapIconsFileName(), iuv0, iuv1, iw, ih) && iw == 512 && ih == 256;
    auto sprite = [&](float tx0, float ty0, float tx1, float ty1, ImVec2 c, float w, float h) {
      const ImVec2 s0(iuv0.x + (iuv1.x - iuv0.x) * tx0 / 512.0f, iuv0.y + (iuv1.y - iuv0.y) * ty0 / 256.0f);
      const ImVec2 s1(iuv0.x + (iuv1.x - iuv0.x) * tx1 / 512.0f, iuv0.y + (iuv1.y - iuv0.y) * ty1 / 256.0f);
      d->AddImage(io.Fonts->TexRef, ImVec2(std::round(c.x - w * 0.5f), std::round(c.y - h * 0.5f)),
                  ImVec2(std::round(c.x - w * 0.5f) + w, std::round(c.y - h * 0.5f) + h), s0, s1);
    };
#if defined(BF_DEV_TOOLS)
    // BF_DEV_PAUSEMAP=1: what the map is given, every 3 s (the minimap's icons by their atlas picture, with a count).
    {
      static const bool on = std::getenv("BF_DEV_PAUSEMAP") != nullptr;
      static double logged = 0;
      if (on && ImGui::GetTime() - logged > 3.0) {
        logged = ImGui::GetTime();
        std::map<std::tuple<int, int, int, int, bool, uint32_t>, int> seen;
        for (const MapIcon& i : MapIcons())
          ++seen[{int(std::lround(i.u0 * 512)), int(std::lround(i.v0 * 256)), int(std::lround((i.u1 - i.u0) * 512)),
                  int(std::lround((i.v1 - i.v0) * 256)), i.flag, i.color}];
        std::string text;
        for (const auto& [k, n] : seen)
          text += fmt::format(" [{},{} {}x{}{} colour {} x{}]", std::get<0>(k), std::get<1>(k), std::get<2>(k), std::get<3>(k),
                              std::get<4>(k) ? " flag" : "", std::get<5>(k), n);
        REXLOG_INFO("BF pause map: {} icon pictures (atlas {}):{}", seen.size(), icons ? "ready" : "not ready", text);
      }
    }
#endif
    const std::vector<MapPlayer> players = MapPlayers();
    if (icons) {
      for (const MapIcon& i : MapIcons()) {
        if (i.flag) continue;  // the points' own flags are drawn below, larger and lettered
        const float tw = (i.u1 - i.u0) * 512.0f, th = (i.v1 - i.v0) * 256.0f;
        if (tw < 2 || th < 2 || tw > 80 || th > 80) continue;
        // The players' arrows (the player's own at 305, 0, everyone else's at 277, 66): the players are drawn below
        // from the game's player list (the minimap's arrows are there only while it is drawn); an arrow of no player
        // in that list stays, larger.
        const int ix = int(std::lround(i.u0 * 512)), iy = int(std::lround(i.v0 * 256));
        if (ix == 305 && iy == 0) continue;
        const bool arrow = ix == 277 && iy == 66;
        if (arrow && std::any_of(players.begin(), players.end(),
                                 [&](const MapPlayer& m) { return std::hypot(m.x - i.x, m.z - i.z) < 1.5f; }))
          continue;
        const float k = st(arrow ? 0.8f : 0.5f) * (tw > 40 ? 0.5f : 1.0f);  // the atlas's 64 texel pictures as its 32 ones
        sprite(i.u0 * 512.0f, i.v0 * 256.0f, i.u1 * 512.0f, i.v1 * 256.0f, to_screen(i.x, i.z), tw * k, th * k);
      }
    }
    // A point's colour: as the game's own maps show it now; else by its owner: blue the player's team, red the other
    // (before the team is known, blue the first team and red the second).
    const int team = comms::Team();
    const bool letters = REXCVAR_GET(bf_flag_letters);
    auto kind_of = [team](const CapturePoint& p) {
      if (p.shown >= 0) return p.shown;
      return p.owner == 0 ? 0 : team > 0 ? (p.owner == team ? 1 : 2) : p.owner;
    };
    const bool ctf_flags = ctf::HideConquestFlags();  // Capture the Flag: no capture points, the two flags below
    for (const CapturePoint& p : points) {
      if (p.letter < 0 || rush::on() || (ctf_flags && !bf::reborn::ctf_places::made())) continue;  // ours: free points on Wake Island, Iwo Jima; Rush has none
      const int kind = kind_of(p);
      if (p.contested && int(ImGui::GetTime() * 4.0) % 2 == 1) continue;  // being taken: it blinks, as in the game
      const ImVec2 c = kept(to_screen(p.x, p.z), st(10));
      if (icons && letters) {
        const FlagRect r = LetteredFlag(kind, p.letter);
        sprite(float(r.x), float(r.y), float(r.x + r.w), float(r.y + r.h), c, st(28), st(28));
      } else if (icons) {  // the plain flag (20 x 14 texels) at about the lettered one's size
        const FlagRect r = PlainFlag(kind);
        sprite(float(r.x), float(r.y), float(r.x + r.w), float(r.y + r.h), c, st(26), st(18.2f));
      } else {  // the icon picture is not in the cache yet: a disc in the owner's colour (with the letter)
        const ImU32 fill = kind == 0 ? IM_COL32(236, 232, 220, 255) : kind == 1 ? IM_COL32(40, 96, 170, 255) : IM_COL32(176, 52, 40, 255);
        d->AddCircleFilled(c, st(9), fill, 24);
        d->AddCircle(c, st(9), IM_COL32(16, 18, 14, 255), 24, std::max(1.0f, st(1.2f)));
        if (!letters) continue;
        const char letter[2] = {char('A' + p.letter), 0};
        const float lw = kit::TextWidth(f.ui_bold, st(12.75f), letter);
        kit::AddText(d, f.ui_bold, st(12.75f), ImVec2(c.x - lw * 0.5f, c.y - st(11) * 0.72f), kind == 0 ? kit::kInk : IM_COL32(255, 255, 255, 255), letter);
      }
    }
    // Capture the Flag (ctf_ui.cpp, D322): each team's national flag where it is, at its base, with its carrier
    // (blinking) or where it lies, kept at the map's edge as the points' flags are.
    if (ctf_flags && icons)
      for (const ctf::MapFlag& m : ctf::MapFlags()) {
        const ctf::AtlasRect r = ctf::NationalFlagRect(m.team);
        sprite(float(r.x), float(r.y), float(r.x + r.w), float(r.y + r.h), kept(to_screen(m.x, m.z), st(12)), st(30), st(19));
      }
    // Ours: Rush. Its stations, one that has blown up in grey.
    if (rushed.fresh()) {
      kit::KeepColours keep_palette(cv::Recolouring() ? d : nullptr);
      for (const rush::MapStation& s : rush::map_stations(true))
        rush::DrawStationMark(d, kept(to_screen(s.x, s.z), st(12)), st(8), s);
    }
    // An arrow at `c` pointing along the world's (dx, dz), `r` long, or a disc when it points nowhere.
    auto arrow = [&](ImVec2 c, float dx, float dz, float r, ImU32 fill) {
      const ImVec2 heading = turned(dx, dz);  // on the map
      const float len = std::hypot(heading.x, heading.y);
      if (len < 0.001f) {
        d->AddCircleFilled(c, r * 0.6f, IM_COL32(12, 16, 20, 255), 16);
        d->AddCircleFilled(c, r * 0.45f, fill, 16);
        return;
      }
      const ImVec2 dir(heading.x / len, heading.y / len), perp(-dir.y, dir.x);
      const ImVec2 tip(c.x + dir.x * r, c.y + dir.y * r);
      const ImVec2 l(c.x - dir.x * r * 0.72f + perp.x * r * 0.66f, c.y - dir.y * r * 0.72f + perp.y * r * 0.66f);
      const ImVec2 rr(c.x - dir.x * r * 0.72f - perp.x * r * 0.66f, c.y - dir.y * r * 0.72f - perp.y * r * 0.66f);
      const ImVec2 notch(c.x - dir.x * r * 0.3f, c.y - dir.y * r * 0.3f);
      const ImVec2 shape[4] = {tip, l, notch, rr};
      d->AddTriangleFilled(tip, l, notch, fill);
      d->AddTriangleFilled(tip, notch, rr, fill);
      d->AddPolyline(shape, 4, IM_COL32(12, 16, 20, 255), ImDrawFlags_Closed, std::max(1.0f, st(1.3f)));
    };
    // ---- the other players (map_players.cpp): every team mate, and an enemy while the game shows him; blue, the
    // squad's green, red, each an arrow the way he faces. One outside the view is not drawn (its edge is the flags').
    for (const MapPlayer& m : players) {
      const ImVec2 c = to_screen(m.x, m.z);
      if (c.x < m0.x || c.x > m1.x || c.y < m0.y || c.y > m1.y) continue;
      // With Colour vision on, the palette's colours as checked (colour_vision.h): the new UI's recolouring would make
      // Tritanopia's squad green its yellow. Off: as before.
      kit::KeepColours keep_palette(cv::Recolouring() ? d : nullptr);
      // The squad's a brighter green (TekRantGaming, 18 Nov 2026), as the game's own icons now (squad_colors.cpp).
      // Since 29 Nov 2026 (GitHub issue 102) the Squad colour chosen in Settings, Gameplay, when it is not Radar green.
      ImU32 squad_fill = IM_COL32(70, 235, 90, 255);
      if (uint8_t rgb[3]; SquadColourChosen(rgb)) squad_fill = IM_COL32(rgb[0], rgb[1], rgb[2], 255);
      if (cv::Recolouring()) squad_fill = cv::Im(cv::kSquad, squad_fill);  // colour vision (colour_vision.h)
      const ImU32 fill = m.enemy ? cv::Im(cv::kEnemy, IM_COL32(214, 58, 44, 255))
                         : m.squad ? squad_fill
                                   : cv::Im(cv::kFriendly, IM_COL32(66, 140, 232, 255));
      arrow(c, m.fx * kFacing, m.fz * kFacing, st(6.5f), fill);
    }
    // ---- the player: where the camera is, and where it looks
    float pos[3], right[3], back[3];
    if (comms::Camera(pos, right, back)) {
      float dx = -back[0], dz = -back[2];
      if (std::hypot(dx, dz) < 0.35f) {  // looking steeply down (a bomb sight) or up: the top of the view leads
        const float ux = back[1] * right[2] - back[2] * right[1], uz = back[0] * right[1] - back[1] * right[0];
        const float sign = back[1] > 0 ? 1.0f : -1.0f;  // back points up when the camera looks down
        dx = ux * sign, dz = uz * sign;
      }
      ImU32 own = IM_COL32(122, 196, 70, 255);  // the Squad colour chosen, when it is not Radar green (issue 102)
      if (uint8_t rgb[3]; PlayerColourChosen(rgb)) own = IM_COL32(rgb[0], rgb[1], rgb[2], 255);
      arrow(kept(to_screen(pos[0], pos[2]), st(7)), dx, dz, st(8), own);
    }
    d->PopClipRect();
    d->AddRect(m0, m1, kit::kInk, 0, 0, std::max(1.0f, st(1)));
    // ---- under the map: each point's letter in its owner's colour (only the colour with the letters off), and its
    // name
    {
      // The names in the card's ink: the new UI's dark film card (no paper) its cream text (they were the paper's dark
      // ink on it, too faint to read: TekRantGaming, 18 Dec 2026).
      const ImU32 name_ink = !paper && kit::kNewUi ? kit::film::kText : kit::kInk;
      float lx = x0 + st(2), ly = m1.y + st(8);
      const float size = st(11), line = st(16);
      if (rushed.fresh()) {  // ours: Rush, the base that is fought for and what the dark ground is
        const rush::State& s = rushed.state;
        const std::string name = TRF("{}, base {} of {}", TR(rushed.plan->bases[size_t(std::min(s.base, s.bases - 1))].name.c_str()), std::min(s.base + 1, s.bases), s.bases);
        kit::AddText(d, f.ui, size, ImVec2(lx, ly + (st(12) - size * 1.45f) * 0.5f), name_ink, name.c_str());
        lx += kit::TextWidth(f.ui, size, name) + st(16);
        const ImVec2 c0(lx, ly), c1(lx + st(18), ly + st(12));
        d->AddRectFilled(c0, c1, IM_COL32(38, 58, 70, 255));
        d->AddRectFilled(c0, c1, rush::kClosedGround);
        d->AddRect(c0, c1, IM_COL32(236, 232, 220, 235), 0, 0, std::max(1.0f, st(1)));
        const std::string closed = TR("Closed to your side now");
        kit::AddText(d, f.ui, size, ImVec2(c1.x + st(5), ly + (st(12) - size * 1.45f) * 0.5f), name_ink, closed.c_str());
      }
      for (const CapturePoint& p : points) {
        if (p.letter < 0 || rushed.fresh()) continue;
        const int kind = kind_of(p);
        const char letter[2] = {char('A' + p.letter), 0};
        const std::string name = bf::reborn::arran::way_of(folder) ? lang::T(p.name) : CapturePointTitle(p.name);  // ours: its flags have names of our own
        const float w = st(15) + st(5) + kit::TextWidth(f.ui, size, name) + st(12);
        if (lx + w > x1 + st(2) && lx > x0 + st(2)) lx = x0 + st(2), ly += line;
        const ImVec2 c0(lx, ly), c1(lx + st(15), ly + st(12));
        d->AddRectFilled(c0, c1, kind == 0 ? IM_COL32(250, 248, 240, 255) : kind == 1 ? cv::Im(cv::kFriendly, IM_COL32(40, 96, 170, 255)) : cv::Im(cv::kEnemy, kit::kRed));
        d->AddRect(c0, c1, kit::kInk, 0, 0, 1.0f);
        const float lw = kit::TextWidth(f.ui_bold, size, letter);
        if (letters)
          kit::AddText(d, f.ui_bold, size, ImVec2((c0.x + c1.x - lw) * 0.5f, ly + (st(12) - size * 1.45f) * 0.5f),
                     kind == 0 ? kit::kInk : IM_COL32(255, 255, 255, 255), letter);
        kit::AddText(d, f.ui, size, ImVec2(c1.x + st(5), ly + (st(12) - size * 1.45f) * 0.5f), name_ink, name.c_str());
        lx += w;
      }
    }
    // ---- X, or a click on the map: the island, or the whole battle
    if (has_input && can_zoom && (in.x || (ImGui::IsMouseHoveringRect(m0, m1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))) {
      pause_map_wide_ = !pause_map_wide_;
      REXLOG_INFO("BF pause: the map shows {}", pause_map_wide_ ? "the whole battle" : "the island");
    }
  }
