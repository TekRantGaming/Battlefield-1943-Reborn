  // EXTRAS, the gallery (docs/r2d/extras.md; extras_page.inc has what is shared): art out of the player's own game files, most of it already
  // in their cache for the menus, the rest taken out once. Reborn's own pictures come with the program.
  enum Shelf { kShelfPaintings, kShelfMaps, kShelfPosters, kShelfStamps, kShelfRanks, kShelfFigures, kShelfReborn, kShelves };
  static constexpr const char* kShelfNames[kShelves] = {N_("PAINTINGS"), N_("MAPS AND SKIES"), N_("POSTERS"), N_("STAMPS"), N_("RANKS"), N_("SOLDIERS AND PLANES"), N_("REBORN")};
  struct ExtraItem {
    fs::path file;
    std::string title, line;
    bool trim = false;
  };
  std::vector<std::vector<ExtraItem>> ex_gallery_;
  int ex_shelf_ = 0, ex_item_ = 0;
  float ex_rows_ = 0;
  int ex_rows_to_ = 0;

  void GalleryOpen() {
    static const std::vector<bf::reborn::media::GamePicture> kMade = {
        {"levels/wake_island_s/ui/multiplayer-00.fbrb", "Levels/Wake_island_s/UI/Load_Image_Wake.res", "load_wake.png"},
        {"levels/guadal_canal/ui/multiplayer-00.fbrb", "Levels/Guadal_Canal/UI/Load_Image_Guadal.res", "load_guadalcanal.png"},
        {"levels/iwo_jima_s/ui/multiplayer-00.fbrb", "Levels/Iwo_Jima_s/UI/Load_Image_Iwo.res", "load_iwo.png"},
        {"levels/coral_sea/ui/multiplayer-00.fbrb", "Levels/Coral_sea/UI/Load_Image_Coral.res", "load_coral.png"},
        {"menu/main/mainmenu-00.fbrb", "Menu/images/Trial/EndScreen1.res", "trial_1.png"},
        {"menu/main/mainmenu-00.fbrb", "Menu/images/Trial/EndScreen2.res", "trial_2.png"},
        {"menu/main/mainmenu-00.fbrb", "Menu/images/Trial/EndScreen3.res", "trial_3.png"},
        {"levels/wake_island_s/reduced-level-00.fbrb", "Objects/Beach_Objects/skydome/textures/sky_1.res", "sky_wake.png"},
        {"levels/guadal_canal/reduced-level-00.fbrb", "Objects/Beach_Objects/skydome/textures/sky_GC.res", "sky_guadalcanal.png"},
        {"levels/iwo_jima_s/reduced-level-00.fbrb", "Objects/Beach_Objects/skydome/textures/sky_IJ.res", "sky_iwo.png"},
        {"levels/coral_sea/reduced-level-00.fbrb", "Objects/Beach_Objects/skydome/textures/sky_CS.res", "sky_coral.png"}};
    if (const fs::path game = game_dir_ ? game_dir_() : fs::path(); !game.empty()) bf::reborn::media::make_game_pictures(game, ExCache() / "art", kMade);
    const fs::path art = ExCache() / "art", kept = UserDir() / "cache" / "extracted", menu = kept / "menu", ours = ExecutableDir() / "data" / "loading";
    ex_gallery_.assign(kShelves, {});
    const auto add = [&](Shelf s, const fs::path& file, const std::string& title, const std::string& line, bool trim = false) { ex_gallery_[s].push_back({file, title, line, trim}); };
    const std::string kIsles[] = {"Wake Island", "Guadalcanal", "Iwo Jima", "Coral Sea"};
    const char* const kShort[] = {"wake", "guadalcanal", "iwo", "coral"};
    for (int i = 0; i < 4; ++i) add(kShelfPaintings, art / (std::string("load_") + kShort[i] + ".png"), MapShown(kIsles[i]), TR("Seen while the map loads"));
    add(kShelfPaintings, kept / "startup" / "card5.png", "Battlefield 1943", TR("The card of the first seconds"));
    for (int i = 1; i <= 3; ++i) add(kShelfPaintings, art / fmt::format("trial_{}.png", i), TRF("Above the clouds, {}", i), TR("From the end of the trial version"));
    const char* const kMini[] = {"wake_island_s", "guadal_canal", "iwo_jima_s", "coral_sea"};
    for (int i = 0; i < 4; ++i) add(kShelfMaps, kept / "minimap" / (std::string(kMini[i]) + ".png"), MapShown(kIsles[i]), TR("The map one opens in the battle"));
    for (int i = 0; i < 4; ++i) add(kShelfMaps, art / (std::string("sky_") + kShort[i] + ".png"), TRF("The sky over {}", kIsles[i]), TR("All around, as the game draws it"));
    for (const career::Award& a : career::Awards()) add(a.Stamp() ? kShelfStamps : kShelfPosters, menu / (career::AwardArt(a) + ".png"), career::AwardName(a), career::AwardText(a));
    for (int i = 1; i <= career::kTopRank; ++i) add(kShelfRanks, menu / fmt::format("rank_{:02}.png", i), career::RankName(i), TRF("Rank {}", i), true);
    const std::string us = TR("United States Marine Corps"), jp = TR("Imperial Japanese Navy");
    add(kShelfFigures, menu / "portrait_us_rifleman.png", TR("Infantryman"), us, true), add(kShelfFigures, menu / "portrait_ijn_c.png", TR("Rifleman"), us, true);
    add(kShelfFigures, menu / "portrait_us_infantry.png", TR("Scout"), us, true), add(kShelfFigures, menu / "portrait_ijn_b.png", TR("Infantryman"), jp, true);
    add(kShelfFigures, menu / "portrait_ijn_a.png", TR("Rifleman"), jp, true), add(kShelfFigures, menu / "portrait_us_scout.png", TR("Scout"), jp, true);
    add(kShelfFigures, menu / "corsair.png", "F4U Corsair", us, true), add(kShelfFigures, menu / "zero.png", "A6M Zero", jp, true);
    for (int i = 1; i <= 3; ++i) add(kShelfFigures, menu / fmt::format("dogtag_{}.png", i), TR("Dog tags"), i == 1 ? TR("Rust") : i == 2 ? TR("Steel") : TR("Gold"), true);
    const std::pair<const char*, const char*> kHours[] = {{"day", N_("By day")}, {"dawn", N_("At dawn")}, {"night", N_("By night")}};
    for (int i = 0; i < 4; ++i)
      for (const auto& [file, name] : kHours) add(kShelfReborn, ours / "maps" / (std::string(kShort[i]) + "-" + file + ".jpg"), MapShown(kIsles[i]), TR(name));
    for (const auto& [file, name] : kHours) add(kShelfReborn, ours / "maps" / (std::string("large-") + file + ".jpg"), TR("Large Conquest"), TR(name));
    for (const auto& [file, name] : {std::pair{"squad", N_("The squad")}, {"tank", N_("Armour")}, {"fight", N_("The fight")}, {"destruction", N_("What is left")},
                                     {"dawn", N_("First light")}, {"island", N_("The island")}, {"base", N_("The base")}, {"carrier", N_("The carrier")}, {"coral", N_("Over the Coral Sea")},
                                     {"boats", N_("The boats")}, {"bomber", N_("The bomber")}, {"storm", N_("The storm")}, {"menu", N_("The beach")}})
      add(kShelfReborn, ours / (std::string(file) + ".jpg"), TR(name), TR("From Reborn"));
    std::error_code rush_ec;  // Rush's picture and those of the maps of our own, once they are there
    if (fs::exists(ours / "kinds" / "rush.jpg", rush_ec)) add(kShelfReborn, ours / "kinds" / "rush.jpg", TR("Rush"), TR("From Reborn"));
    for (const auto& m : bf::reborn::rush::kMaps)
      for (const auto& [file, name] : kHours)
        if (const fs::path p = ours / "maps" / (std::string(m.menu) + "-" + file + ".jpg"); !bf::reborn::rush::island_title(m.title) && fs::exists(p, rush_ec))
          add(kShelfReborn, p, MapShown(std::string(m.title)), TR(name));
    ex_shelf_ = std::clamp(ex_shelf_, 0, kShelves - 1), ex_item_ = std::clamp(ex_item_, 0, int(ex_gallery_[size_t(ex_shelf_)].size()) - 1);
    ex_rows_to_ = 0, ex_rows_ = 0;
  }
  const ExtraPicture* ExItemPicture(int shelf, int i, bool large) {
    const ExtraItem& it = ex_gallery_[size_t(shelf)][size_t(i)];
    const std::string name = fmt::format("{}/{}/{}", large ? "art" : "small", shelf, i);
    if (const auto at = ex_pictures_.find(name); at != ex_pictures_.end()) return ExPictureOf(name, {});
    std::error_code error;
    if (!fs::exists(it.file, error)) return nullptr;  // it is being made
    return ExPictureOf(name, [&] {
      bf::reborn::media::PictureOrder o;
      o.sources.push_back(ExUtf8(it.file)), o.trim = it.trim;
      o.widest = large ? 0 : 512, o.grow = large;
      return o;
    });
  }

  void GalleryPage(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    NotePage("extras_gallery");
    const kit::Fonts& f = kit::GetFonts();
    std::vector<std::string> tabs;
    for (const char* n : kShelfNames) tabs.push_back(TR(n));
    if (const int to = ExHead(d, st, TR("GALLERY"), tabs, ex_shelf_, in); to != ex_shelf_) ex_shelf_ = to, ex_item_ = 0, ex_rows_to_ = 0, ex_rows_ = 0;
    const std::vector<ExtraItem>& all = ex_gallery_[size_t(ex_shelf_)];
    const int count = int(all.size()), across = ex_shelf_ == kShelfRanks ? 8 : ex_shelf_ == kShelfFigures ? 6 : 4;
    const int down = ex_shelf_ == kShelfRanks ? 3 : ex_shelf_ == kShelfFigures ? 2 : 3, rows = (count + across - 1) / across;
    if (in.left) ex_item_ = (ex_item_ + count - 1) % count;
    if (in.right) ex_item_ = (ex_item_ + 1) % count;
    if (in.up && ex_item_ >= across) ex_item_ -= across;
    if (in.down && ex_item_ / across + 1 < rows) ex_item_ = std::min(count - 1, ex_item_ + across);
    if (in.left || in.right || in.up || in.down) ex_rows_to_ = std::clamp(ex_rows_to_, ex_item_ / across - down + 1, ex_item_ / across);
    const ImVec2 a = st.P(43, 141), b = st.P(1237, 648);
    ScenePanel(d, a, b, st.u, 214);
    if (io.MouseWheel != 0) ex_rows_to_ -= io.MouseWheel > 0 ? 1 : -1;
    ex_rows_to_ = std::clamp(ex_rows_to_, 0, std::max(0, rows - down));
    ex_rows_ += (float(ex_rows_to_) - ex_rows_) * (1 - std::exp(-PanelStep(io) * 16));
    if (std::fabs(ex_rows_ - float(ex_rows_to_)) < 0.003f) ex_rows_ = float(ex_rows_to_);
    const float x0 = a.x + st(12), y0 = a.y + st(10), w = (b.x - a.x - st(30)) / float(across), h = (b.y - a.y - st(16)) / float(down);
    bool open = in.accept;
    d->PushClipRect(ImVec2(a.x, a.y + st(4)), ImVec2(b.x, b.y - st(4)), true);
    for (int i = int(ex_rows_) * across; i < count && float(i / across) < ex_rows_ + float(down); ++i) {
      const ImVec2 c0(x0 + float(i % across) * w, y0 + (float(i / across) - ex_rows_) * h), c1(c0.x + w, c0.y + h);
      if (ImGui::IsMouseHoveringRect(ImVec2(c0.x, std::max(c0.y, a.y)), ImVec2(c1.x, std::min(c1.y, b.y)))) {
        if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0) ex_item_ = i;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ex_item_ = i, open = true;
      }
      const bool on = i == ex_item_;
      const ImVec2 p0(c0.x + st(6), c0.y + st(5)), p1(c1.x - st(6), c1.y - st(27));
      const bool cut = ex_shelf_ == kShelfRanks || ex_shelf_ == kShelfFigures;  // these have no edge of their own
      if (on) d->AddRectFilled(ImVec2(c0.x + st(1), c0.y), ImVec2(c1.x - st(1), c1.y - st(4)), kit::glass::kSelect, st(3)), d->AddRectFilled(ImVec2(c0.x + st(1), c0.y), ImVec2(c0.x + st(5), c1.y - st(4)), kit::kStamp, st(3), ImDrawFlags_RoundCornersLeft);
      if (cut) d->AddRectFilled(p0, p1, IM_COL32(241, 234, 211, on ? 34 : 14), st(2));
      if (const ExtraPicture* p = ExItemPicture(ex_shelf_, i, false)) {
        const ImVec2 m(st(cut ? 7 : 5), st(cut ? 6 : 3));
        if (!cut) {  // a print with its white edge
          const float aspect = float(p->w) / float(std::max(1, p->h)), room_w = p1.x - p0.x - 2 * m.x, room_h = p1.y - p0.y - 2 * m.y;
          const float pw = std::min(room_w, room_h * aspect), ph = pw / aspect;
          const ImVec2 c((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
          d->AddRectFilled(ImVec2(c.x - pw * 0.5f - st(3), c.y - ph * 0.5f - st(3) + st(2)), ImVec2(c.x + pw * 0.5f + st(3), c.y + ph * 0.5f + st(3) + st(2)), IM_COL32(0, 0, 0, 90));
          d->AddRectFilled(ImVec2(c.x - pw * 0.5f - st(3), c.y - ph * 0.5f - st(3)), ImVec2(c.x + pw * 0.5f + st(3), c.y + ph * 0.5f + st(3)), IM_COL32(246, 241, 226, 255));
        }
        ExDraw(d, *p, ImVec2(p0.x + m.x, p0.y + m.y), ImVec2(p1.x - m.x, p1.y - m.y), true);
      }
      const std::string& t = all[size_t(i)].title;
      const float size = std::max(st(11), NpFit(f.ui_bold, st(14), t, w - st(16)));
      const std::string s = GfxCut(f.ui_bold, size, t, w - st(16));
      GfxText(d, f.ui_bold, size, (c0.x + c1.x - kit::TextWidth(f.ui_bold, size, s)) * 0.5f, c1.y - st(16), on ? kit::kCream : kit::glass::kInk2, s);
    }
    d->PopClipRect();
    if (rows > down) {
      const float x = b.x - st(11), top = a.y + st(12), len = b.y - a.y - st(24), part = len * float(down) / float(rows), y = top + (len - part) * ex_rows_ / float(rows - down);
      d->AddRectFilled(ImVec2(x, top), ImVec2(x + st(3), top + len), kit::glass::kRule, st(1.5f)), d->AddRectFilled(ImVec2(x, y), ImVec2(x + st(3), y + part), kit::kStamp, st(1.5f));
    }
    std::vector<Cue> cues = {{kit::Button::kA, TR("LOOK CLOSER")}};
    MusicCue(cues);
    cues.push_back({kit::Button::kB, TR("BACK")});
    Prompts(d, st, st.P(43, 662), cues, in, 15);
    MusicKey(in);
    if (open) PictureOpen(ex_item_);
  }

  // ---- one picture, as large as the window
  float ex_zoom_ = 1, ex_zoom_to_ = 1;
  ImVec2 ex_pan_{0, 0}, ex_pan_to_{0, 0};  // of the picture, in windows
  bool ex_words_ = true;
  void PictureOpen(int i) {
    ex_ = Extra::kPicture, ex_item_ = i;
    ex_zoom_ = ex_zoom_to_ = 1, ex_pan_ = ex_pan_to_ = {0, 0};
    const ExtraItem& it = ex_gallery_[size_t(ex_shelf_)][size_t(i)];
    REXLOG_INFO("BF extras: the picture {} of {}, {}", i + 1, ex_gallery_[size_t(ex_shelf_)].size(), it.file.filename().string());
  }
  void PicturePage(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    NotePage("extras_picture");
    const kit::Fonts& f = kit::GetFonts();
    const std::vector<ExtraItem>& all = ex_gallery_[size_t(ex_shelf_)];
    const int count = int(all.size());
    const ImVec2 sz = io.DisplaySize;
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(14, 15, 11, 255));
    // The room: the whole window, or all above the words.
    const ImVec2 r0(ex_words_ ? st(30) : 0, ex_words_ ? st(24) : 0), r1(sz.x - (ex_words_ ? st(30) : 0), sz.y - (ex_words_ ? st(128) : 0));
    const ImVec2 mid((r0.x + r1.x) * 0.5f, (r0.y + r1.y) * 0.5f);

    // ---- closer and farther, and around
    const float dt = PanelStep(io);
    const float before = ex_zoom_to_;
    if (in.page_down) ex_zoom_to_ *= 1.3f;
    if (in.page_up) ex_zoom_to_ /= 1.3f;
    if (trigger_held_[1]) ex_zoom_to_ *= std::exp(dt * 1.5f);
    if (trigger_held_[0]) ex_zoom_to_ /= std::exp(dt * 1.5f);
    if (io.MouseWheel != 0) ex_zoom_to_ *= std::pow(1.2f, io.MouseWheel);
    ex_zoom_to_ = std::clamp(ex_zoom_to_, 1.0f, 8.0f);
    const ExtraPicture* const p = ExItemPicture(ex_shelf_, ex_item_, true);
    float w = 1, h = 1;
    if (p) {
      const float fit = std::min((r1.x - r0.x) / float(p->w), (r1.y - r0.y) / float(p->h));
      w = float(p->w) * fit, h = float(p->h) * fit;
    }
    if (ex_zoom_to_ != before && io.MouseWheel != 0) {  // what is under the mouse stays there
      const float k = ex_zoom_to_ / before;
      ex_pan_to_.x = (ex_pan_to_.x - (io.MousePos.x - mid.x)) * k + (io.MousePos.x - mid.x), ex_pan_to_.y = (ex_pan_to_.y - (io.MousePos.y - mid.y)) * k + (io.MousePos.y - mid.y);
    } else if (ex_zoom_to_ != before) {
      ex_pan_to_.x *= ex_zoom_to_ / before, ex_pan_to_.y *= ex_zoom_to_ / before;
    }
    const float step = sz.y * 0.09f;
    if (in.left) ex_pan_to_.x += step;
    if (in.right) ex_pan_to_.x -= step;
    if (in.up) ex_pan_to_.y += step;
    if (in.down) ex_pan_to_.y -= step;
    if (io.MouseDown[0]) ex_pan_to_.x += io.MouseDelta.x, ex_pan_to_.y += io.MouseDelta.y, ex_pan_.x += io.MouseDelta.x, ex_pan_.y += io.MouseDelta.y;
    const float far_x = std::max(0.0f, (w * ex_zoom_to_ - (r1.x - r0.x)) * 0.5f), far_y = std::max(0.0f, (h * ex_zoom_to_ - (r1.y - r0.y)) * 0.5f);
    ex_pan_to_.x = std::clamp(ex_pan_to_.x, -far_x, far_x), ex_pan_to_.y = std::clamp(ex_pan_to_.y, -far_y, far_y);
    const float ease = 1 - std::exp(-dt * 14);
    ex_zoom_ += (ex_zoom_to_ - ex_zoom_) * ease, ex_pan_.x += (ex_pan_to_.x - ex_pan_.x) * ease, ex_pan_.y += (ex_pan_to_.y - ex_pan_.y) * ease;
    if (p) {
      const ImVec2 c(mid.x + ex_pan_.x, mid.y + ex_pan_.y);
      const ImVec2 a(c.x - w * ex_zoom_ * 0.5f, c.y - h * ex_zoom_ * 0.5f), b(c.x + w * ex_zoom_ * 0.5f, c.y + h * ex_zoom_ * 0.5f);
      kit::KeepColours keep(d);
      ExDraw(d, *p, a, b, false);
    }

    // ---- the words
    if (ex_words_) {
      const float y = sz.y - st(720);
      d->AddRectFilledMultiColor(ImVec2(0, sz.y - st(150)), sz, IM_COL32(14, 15, 11, 0), IM_COL32(14, 15, 11, 0), IM_COL32(14, 15, 11, 255), IM_COL32(14, 15, 11, 255));
      d->AddRectFilled(ImVec2(0, sz.y - st(104)), sz, IM_COL32(14, 15, 11, 170));
      const ExtraItem& it = all[size_t(ex_item_)];
      const float x0 = st.P(43, 0).x, x1 = st.P(1237, 0).x;
      const std::string title = Upper(it.title), place = fmt::format("{} / {}", ex_item_ + 1, count);
      const float cap = PanelCap(kit::GameFont::kHeadline, st(20), title, st(900));
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x0, y + st(612) - cap * 0.5f), kit::kCream, title);
      GfxText(d, f.ui, st(16), x0, y + st(638), kit::glass::kInk2, it.line, x1 - x0 - st(150));
      GfxTyped(d, st(14), x1, y + st(612), kit::kGold, place, 0, true);
      if (ex_zoom_to_ > 1.02f) GfxTyped(d, st(12), x1, y + st(638), kit::glass::kInk2, fmt::format("{}%", int(std::lround(ex_zoom_to_ * 100))), 0, true);
      std::vector<Cue> cues = {{kit::Button::kLB, TR("BEFORE")}, {kit::Button::kRB, TR("NEXT")}, {kit::Button::kLT, TR("SMALLER")}, {kit::Button::kRT, TR("CLOSER")}};
      if (ex_zoom_to_ > 1.02f) cues.push_back({kit::Button::kDpad, TR("LOOK AROUND"), "Left"});
      cues.push_back({kit::Button::kY, TR("HIDE THE WORDS")});
      MusicCue(cues);
      cues.push_back({kit::Button::kB, TR("BACK")});
      Prompts(d, st, ImVec2(x0, y + st(662)), cues, in, 15);
    }
    MusicKey(in);
    if (in.y) ex_words_ = !ex_words_;
    if (in.prev_tab) return PictureOpen((ex_item_ + count - 1) % count);
    if (in.next_tab) return PictureOpen((ex_item_ + 1) % count);
    if (in.back) {
      if (!ex_words_) return void(ex_words_ = true);  // first the words come back, so that nobody is lost
      ex_ = Extra::kGallery, ex_rows_to_ = std::clamp(ex_rows_to_, 0, 99);
      const int across = ex_shelf_ == kShelfRanks ? 8 : ex_shelf_ == kShelfFigures ? 6 : 4, down = ex_shelf_ == kShelfFigures ? 2 : 3;
      ex_rows_to_ = std::clamp(ex_rows_to_, std::max(0, ex_item_ / across - down + 1), ex_item_ / across), ex_rows_ = float(ex_rows_to_);
    }
  }
