  // EXTRAS, the bonus disc of the game (docs/r2d/extras.md): films to watch, a gallery, the music and the story of the game. A part
  // of Reborn's menu class; the rows that open it are on the main menu's panel (main_menu_page.inc). This file has what the
  // four share, the programme of films and the player. extras_films.inc has the list, extras_gallery.inc and extras_music.inc the
  // rest. Nothing here works, loads or talks to anybody while none of its pages is open.
  static constexpr int kRowWatch = 122, kRowGallery = 123, kRowMusic = 124, kRowRead = 125;  // of the panel, beside Reborn's rows
  enum class Extra { kWatch, kFilm, kGallery, kPicture, kMusic, kRead };
  Extra ex_ = Extra::kWatch;
  bool ex_here_ = false, ex_held_ = false;  // open; and a pop-up of the menu stands over it

  // ---- pictures, each a texture of its own while it is seen
  struct ExtraPicture {
    std::shared_ptr<bf::reborn::media::LoadedPicture> read;
    ImTextureData* texture = nullptr;
    double seen = 0, came = 0;
    int w = 0, h = 0;
  };
  std::map<std::string, ExtraPicture> ex_pictures_;

  static ImTextureData* ExTextureOf(const std::vector<uint8_t>& rgba, int w, int h) {
    ImTextureData* const t = IM_NEW(ImTextureData)();
    t->Create(ImTextureFormat_RGBA32, w, h);
    std::memcpy(t->GetPixels(), rgba.data(), size_t(w) * size_t(h) * 4);
    ImGui::RegisterUserTexture(t);
    return t;
  }
  // The picture of this name, or nullptr while it is read or when there is none.
  const ExtraPicture* ExPictureOf(const std::string& name, const std::function<bf::reborn::media::PictureOrder()>& order) {
    ExtraPicture& p = ex_pictures_[name];
    const double now = ImGui::GetTime();
    if (!p.read) p.read = bf::reborn::media::load_picture(order());
    p.seen = now;
    if (!p.texture && p.read->done.load(std::memory_order_acquire) && !p.read->rgba.empty()) {
      p.w = p.read->width, p.h = p.read->height, p.came = now;
      p.texture = ExTextureOf(p.read->rgba, p.w, p.h);
      p.read->rgba = {};
    }
    return p.texture ? &p : nullptr;
  }
  // Into a..b: cut to its shape, or whole in its middle. Softly in.
  static void ExDraw(ImDrawList* d, const ExtraPicture& p, ImVec2 a, ImVec2 b, bool whole, ImU32 tint = IM_COL32(255, 255, 255, 255)) {
    ImVec2 uv0(0, 0), uv1(1, 1);
    const float box = (b.x - a.x) / std::max(1.0f, b.y - a.y), pic = float(p.w) / float(std::max(1, p.h));
    if (whole) {
      if (pic > box) { const float h = (b.x - a.x) / pic, y = (a.y + b.y - h) * 0.5f; a.y = y, b.y = y + h; }
      else { const float w = (b.y - a.y) * pic, x = (a.x + b.x - w) * 0.5f; a.x = x, b.x = x + w; }
    } else if (pic > box) {
      uv0.x = (1 - box / pic) * 0.5f, uv1.x = 1 - uv0.x;
    } else {
      uv0.y = (1 - pic / box) * 0.5f, uv1.y = 1 - uv0.y;
    }
    d->AddImage(p.texture->GetTexRef(), a, b, uv0, uv1, Faded(tint, std::clamp(float(ImGui::GetTime() - p.came) / 0.25f, 0.0f, 1.0f)));
  }
  void ExDropPictures(double older) {
    for (auto it = ex_pictures_.begin(); it != ex_pictures_.end();) {
      if (ImGui::GetTime() - it->second.seen < older) { ++it; continue; }
      if (it->second.texture) load_gone_.push_back(it->second.texture);
      it = ex_pictures_.erase(it);
    }
  }
  fs::path ExCache() const { return UserDir() / "cache" / "extras"; }
  static std::string ExUtf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
  }

  // ---- open and shut
  void OpenExtras(int row) {
    page_ = Page::kExtras;
    ex_ = row == kRowGallery ? Extra::kGallery : row == kRowMusic ? Extra::kMusic : row == kRowRead ? Extra::kRead : Extra::kWatch;
    REXLOG_INFO("BF extras: {}", row == kRowGallery ? "gallery" : row == kRowMusic ? "music" : row == kRowRead ? "read" : "watch");
    ExSeenRead();
    ex_volume_ = std::clamp(std::atoi(settings_.Get("extras_volume", "80").c_str()), 0, 100);
    ex_decoders_ = bf::reborn::media::decoders_here(), ex_tube_here_ = news::VideoAvailable();
    if (ex_ == Extra::kWatch) ExChapter(ex_chapter_);
    if (ex_ == Extra::kGallery) GalleryOpen();
  }
  // Each frame, whatever is up. `popup`: something of the menu stands over the page, so a film waits.
  void ExtrasTick(bool popup) {
    const bool here = open_ && page_ == Page::kExtras;
    if (ExtrasRoom()) {
      MusicTick();
    } else if (ex_tune_ || ex_making_) {
      ex_tune_.reset(), ex_making_.reset();
      REXLOG_INFO("BF extras: the music is over");
    }
    if (!here) {
      if (ex_here_) {
        ExFilmEnd(), ex_all_ = false;
        bf::reborn::media::forget_pictures(), ExDropPictures(0), ex_gallery_.clear();
        REXLOG_INFO("BF extras: closed");
      }
      ex_here_ = ex_held_ = false;
      return;
    }
    ex_here_ = true;
    if (popup != ex_held_) {
      ex_held_ = popup;
      if (ex_play_) {
        if (popup) ex_held_play_ = ex_play_->wants_to_play(), ex_play_->play(false);
        else if (ex_held_play_) ex_play_->play(true);
      } else if (ex_ == Extra::kFilm && ex_by_tube_) {  // its view is a window: it would stand over the pop-up
        if (popup) ex_from_ = news::VideoNow().at, news::VideoHide();
        else news::VideoBeginAt(ex_from_);
      }
    }
    ExDropPictures(6);
  }
  // The music goes on from page to page, also over the sheet of EXTRAS on the main menu, and ends where one leaves that.
  bool ExtrasRoom() const {
    return open_ && (page_ == Page::kExtras || ((page_ == Page::kMain || page_ == Page::kHome) && panel_in_ && panel_main_ == 3));
  }
  // Whether the menu's own music is to be quiet.
  bool ExtrasSounds() const { return (page_ == Page::kExtras && ex_ == Extra::kFilm) || ((ex_tune_ || ex_making_) && ExtrasRoom()); }
  int ExtrasPlace() const {
    return int(ex_) + 8 * (ex_chapter_ + 16 * (ex_row_ + 128 * (ex_shelf_ + 16 * (ex_item_ + 128 * (ex_track_ + 16 * ex_leaf_)))));
  }
  float ExGain() {  // the master volume counts, as everywhere
    return float(ex_volume_) / 100.0f * std::clamp(float(std::atof(Cvar("bf_master_volume").c_str())) / 100.0f, 0.0f, 1.0f);
  }
  void ExVolume(int to) {
    ex_volume_ = std::clamp(to, 0, 100), ex_volume_at_ = ImGui::GetTime();
    settings_.values["extras_volume"] = std::to_string(ex_volume_);  // kept with the next thing that is
    if (ex_play_) ex_play_->volume(ExGain());
    if (ex_tune_) ex_tune_->volume(ExGain());
    if (ex_by_tube_ && ex_ == Extra::kFilm) news::VideoVolume(int(std::lround(ExGain() * 100)));
  }

  // ---- what the four pages share
  // The page's name with its chapters beside it, LB and RB at their ends. The chapter that is taken now.
  int ExHead(ImDrawList* d, const Stage& st, const std::string& title, const std::vector<std::string>& tabs, int now, Input& in) {
    const float my = st.P(0, 108).y, right = st.P(1237, 0).x;
    const float cap = PanelCap(kit::GameFont::kHeadline, st(27), title, st(300));
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(st.P(43, 0).x, my - cap * 0.5f), kit::kCream, title);
    if (tabs.size() < 2) return now;
    float x = st.P(43, 0).x + kit::GameTextWidth(kit::GameFont::kHeadline, cap, title) + st(26);
    const float g = st(22), glyphs = kit::Glyph(nullptr, PromptStyle(), kit::Button::kLB, KeyFor(kit::Button::kLB), ImVec2(0, 0), g, false) +
                                     kit::Glyph(nullptr, PromptStyle(), kit::Button::kRB, KeyFor(kit::Button::kRB), ImVec2(0, 0), g, false) + st(18);
    float size = st(12.5f), pad = st(13), sum = 0;
    for (int go = 0; go < 24; ++go) {
      sum = 0;
      for (const std::string& t : tabs) sum += kit::GameTextWidth(kit::GameFont::kHeadline, size, t) + 2 * pad + st(3);
      if (sum + glyphs <= right - x) break;
      size *= 0.96f, pad *= 0.94f;
    }
    x += kit::Glyph(d, PromptStyle(), kit::Button::kLB, KeyFor(kit::Button::kLB), ImVec2(x, my), g) + st(9);
    int to = now;
    if (in.prev_tab) to = (now + int(tabs.size()) - 1) % int(tabs.size());
    if (in.next_tab) to = (now + 1) % int(tabs.size());
    for (int i = 0; i < int(tabs.size()); ++i) {
      const float w = kit::GameTextWidth(kit::GameFont::kHeadline, size, tabs[size_t(i)]) + 2 * pad;
      const ImVec2 a(x, my - st(15.5f)), b(x + w, my + st(15.5f));
      const bool over = ImGui::IsMouseHoveringRect(a, b);
      d->AddRectFilled(a, b, i == now ? kit::kStamp : over ? IM_COL32(60, 64, 46, 230) : IM_COL32(24, 26, 18, 214), st(2));
      if (i != now) d->AddRect(a, b, IM_COL32(241, 234, 211, 40), st(2), 0, 1.0f);
      kit::GameText(d, kit::GameFont::kHeadline, size, ImVec2(x + pad, my - size * 0.5f), i == now ? kit::kCream : kit::glass::kInk2, tabs[size_t(i)]);
      if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) to = i;
      x += w + st(3);
    }
    kit::Glyph(d, PromptStyle(), kit::Button::kRB, KeyFor(kit::Button::kRB), ImVec2(x + st(6), my), g);
    return to;
  }
  static std::string ExTime(double seconds) {
    const int s = std::max(0, int(seconds));
    return s >= 3600 ? fmt::format("{}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60) : fmt::format("{}:{:02}", s / 60, s % 60);
  }
  // A list on paper: which rows are seen, the chosen one glides, the wheel turns it. `row` draws one, with whether it is chosen.
  float ex_top_ = 0, ex_glide_ = -1;
  int ex_top_to_ = 0;
  template <class Row>
  bool ExList(ImDrawList* d, const ImGuiIO& io, const Stage& st, ImVec2 a, ImVec2 b, int count, int shown, int& at, const Input& in, Row&& row) {
    GfxSheet(d, st, a, b);
    const int before = at;
    if (in.up) at = (at + count - 1) % count;
    if (in.down) at = (at + 1) % count;
    const ImVec2 in_a(a.x + st(8), a.y + st(9)), in_b(b.x - st(count > shown ? 17 : 8), b.y - st(9));
    const float h = (in_b.y - in_a.y) / float(shown);
    const int most = std::max(0, count - shown);
    if (at != before) ex_top_to_ = std::clamp(ex_top_to_, at - shown + 1, at);
    const bool over_list = ImGui::IsMouseHoveringRect(a, b);
    if (over_list && io.MouseWheel != 0) ex_top_to_ -= int(std::lround(io.MouseWheel)) * 2;
    ex_top_to_ = std::clamp(ex_top_to_, 0, most);
    const float ease = 1 - std::exp(-PanelStep(io) * 18);
    ex_top_ += (float(ex_top_to_) - ex_top_) * ease;
    if (std::fabs(ex_top_ - float(ex_top_to_)) < 0.004f) ex_top_ = float(ex_top_to_);
    if (ex_glide_ < 0) ex_glide_ = float(at);
    ex_glide_ += (float(at) - ex_glide_) * (1 - std::exp(-PanelStep(io) * 22));
    if (std::fabs(ex_glide_ - float(at)) < 0.004f) ex_glide_ = float(at);
    d->PushClipRect(ImVec2(a.x, in_a.y), ImVec2(b.x, in_b.y), true);
    const float sel = in_a.y + (ex_glide_ - ex_top_) * h;
    kit::SelectedRow(d, ImVec2(in_a.x, sel + st(1)), ImVec2(in_b.x, sel + h - st(4)), st.u);
    bool clicked = false;
    for (int i = std::max(0, int(ex_top_)); i < count && float(i) < ex_top_ + float(shown); ++i) {
      const ImVec2 r0(in_a.x, in_a.y + (float(i) - ex_top_) * h), r1(in_b.x, r0.y + h);
      if (over_list && ImGui::IsMouseHoveringRect(r0, r1)) {
        if (io.MouseDelta.x != 0 || io.MouseDelta.y != 0) at = i;
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) at = i, clicked = true;
      }
      row(i, r0, r1, std::fabs(ex_glide_ - float(i)) < 0.5f);
    }
    d->PopClipRect();
    if (count > shown) {
      const float x = b.x - st(11), len = (in_b.y - in_a.y) * float(shown) / float(count), y = in_a.y + (in_b.y - in_a.y - len) * ex_top_ / float(most);
      d->AddRectFilled(ImVec2(x, in_a.y), ImVec2(x + st(3), in_b.y), kit::paper::kRule, st(1.5f));
      d->AddRectFilled(ImVec2(x, y), ImVec2(x + st(3), y + len), kit::kStamp, st(1.5f));
    }
    return clicked;
  }
  // A line one can take hold of: how far it is, or where the mouse put it (`moved`, once it lets go when `late`).
  bool ex_grab_[2] = {};  // the place, the volume
  bool ExSlide(ImDrawList* d, const ImGuiIO& io, const Stage& st, ImVec2 a, ImVec2 b, float part, float there, int which, bool late, float& to) {
    const float my = (a.y + b.y) * 0.5f, t = st(2.2f);
    const bool over = ImGui::IsMouseHoveringRect(ImVec2(a.x - st(8), my - st(14)), ImVec2(b.x + st(8), my + st(14)));
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) ex_grab_[which] = true;
    const bool held = ex_grab_[which];
    if (held) part = std::clamp((io.MousePos.x - a.x) / (b.x - a.x), 0.0f, 1.0f);
    d->AddRectFilled(ImVec2(a.x, my - t), ImVec2(b.x, my + t), IM_COL32(241, 234, 211, 48), t);
    if (there > part) d->AddRectFilled(ImVec2(a.x, my - t), ImVec2(a.x + (b.x - a.x) * std::min(1.0f, there), my + t), IM_COL32(241, 234, 211, 70), t);
    const float x = a.x + (b.x - a.x) * std::clamp(part, 0.0f, 1.0f);
    d->AddRectFilled(ImVec2(a.x, my - t), ImVec2(x, my + t), kit::kGreenBright, t);
    d->AddCircleFilled(ImVec2(x, my), st(held || over ? 7.5f : 5.5f), kit::kCream);
    if (!held) return false;
    to = part;
    const bool let = !io.MouseDown[0];
    if (let) ex_grab_[which] = false;
    return !late || let;
  }
  void ExVolumeBar(ImDrawList* d, const ImGuiIO& io, const Stage& st, float x, float my, float w) {
    PanelIcon(d, st, kIconSpeaker, ImVec2(x + st(9), my), st(9), kit::glass::kInk2);
    float to = 0;
    if (ExSlide(d, io, st, ImVec2(x + st(26), my), ImVec2(x + w, my), float(ex_volume_) / 100.0f, 0, 1, false, to)) ExVolume(int(std::lround(to * 100)));
  }

  // ---- what was seen, and where one stopped
#include <bf/reborn/menu/extras_films.inc>
  std::map<std::string, int> ex_seen_;  // seconds, or -1: to its end
  static std::string ExName(const FilmOf& f) {
    const std::string a = f.archive;
    return a.empty() ? std::string(f.tube) : a.substr(0, a.find('/'));
  }
  void ExSeenRead() {
    ex_seen_.clear();
    std::istringstream all(settings_.Get("extras_seen", ""));
    for (std::string one; std::getline(all, one, ',');)
      if (const size_t at = one.rfind(':'); at != std::string::npos) ex_seen_[one.substr(0, at)] = std::atoi(one.c_str() + at + 1);
  }
  void ExSeenKeep(const std::string& name, int seconds) {
    ex_seen_[name] = seconds;
    std::string all;
    for (const auto& [n, s] : ex_seen_) all += (all.empty() ? "" : ",") + n + ":" + std::to_string(s);
    settings_.values["extras_seen"] = all;
    settings_.Save();
  }
  int ExSeen(const FilmOf& f) const {
    const auto it = ex_seen_.find(ExName(f));
    return it == ex_seen_.end() ? 0 : it->second;
  }

  // ---- WATCH: the programme
  int ex_chapter_ = 0, ex_row_ = 0;
  std::vector<int> ex_films_;  // of the chapter, those that play here
  bool ex_decoders_ = true, ex_tube_here_ = false;
  bool ExPlays(const FilmOf& f) const { return (*f.archive && ex_decoders_) || (*f.tube && ex_tube_here_); }
  void ExChapter(int chapter) {
    for (int go = 0; go < kFilmChapters; ++go, chapter = (chapter + 1) % kFilmChapters) {
      ex_films_.clear();
      for (int i = 0; i < int(std::size(kFilms)); ++i)
        if (kFilms[i].chapter == chapter && ExPlays(kFilms[i])) ex_films_.push_back(i);
      if (!ex_films_.empty()) break;
    }
    if (ex_chapter_ != chapter) ex_row_ = 0;
    ex_chapter_ = chapter, ex_row_ = std::clamp(ex_row_, 0, std::max(0, int(ex_films_.size()) - 1));
    ex_top_to_ = std::clamp(ex_row_ - 3, 0, std::max(0, int(ex_films_.size()) - 8)), ex_top_ = float(ex_top_to_), ex_glide_ = -1;
  }
  const ExtraPicture* ExFilmPicture(int film, bool large) {
    return ExPictureOf((large ? "film/" : "print/") + std::to_string(film), [&] {
      const FilmOf& f = kFilms[film];
      const std::string item = ExName(f), picture = f.picture;
      bf::reborn::media::PictureOrder o;
      o.cache = ExCache() / "prints", o.widest = large ? 1280 : 256;
      if (!picture.empty()) o.sources.push_back(picture.starts_with("https://") ? picture : "https://archive.org/download/" + picture);
      if (item.starts_with("youtube-")) o.sources.push_back("https://archive.org/download/" + item + "/" + f.tube + ".jpg");
      if (*f.tube)
        for (const char* size : {"hq720", "hqdefault"}) o.sources.push_back(std::string("https://i.ytimg.com/vi/") + f.tube + "/" + size + ".jpg");
      if (*f.archive) o.sources.push_back("https://archive.org/services/img/" + item);
      return o;
    });
  }
  static std::string ExMade(const FilmOf& f) {
    return std::string(f.maker) + ", " + (f.month ? fmt::format("{}/{}", f.month, f.year) : std::to_string(f.year));
  }
  void WatchPage(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    NotePage("extras_watch");
    const kit::Fonts& f = kit::GetFonts();
    std::vector<std::string> tabs;
    std::vector<int> chapters;
    int now = 0;
    for (int c = 0; c < kFilmChapters; ++c) {
      if (std::none_of(std::begin(kFilms), std::end(kFilms), [&](const FilmOf& x) { return x.chapter == c && ExPlays(x); })) continue;
      if (c == ex_chapter_) now = int(tabs.size());
      tabs.push_back(TR(kFilmChapterNames[c])), chapters.push_back(c);
    }
    if (tabs.empty()) {  // no decoder at all
      ExHead(d, st, TR("WATCH"), {}, 0, in);
      Prompts(d, st, st.P(43, 662), {{kit::Button::kB, TR("BACK")}}, in, 15);
      const ImVec2 a = st.P(43, 141), b = st.P(1237, 648);
      ScenePanel(d, a, b, st.u, 214);
      kit::Wrapped(d, f.ui, st(20), ImVec2(a.x + st(40), a.y + st(40)), kit::kCream,
                   TR("This system has no decoder for these films. On Windows it is the Media Feature Pack, on Linux the libavcodec of FFmpeg."), b.x - a.x - st(80));
      return;
    }
    if (const int to = ExHead(d, st, TR("WATCH"), tabs, now, in); to != now) ExChapter(chapters[size_t(to)]);

    // ---- the programme, on paper
    const ImVec2 a = st.P(43, 141), b = st.P(478, 648);
    bool play = ExList(d, io, st, a, b, int(ex_films_.size()), 8, ex_row_, in, [&](int i, ImVec2 r0, ImVec2 r1, bool on) {
      const FilmOf& film = kFilms[ex_films_[size_t(i)]];
      const float my = (r0.y + r1.y) * 0.5f - st(1.5f), h = st(46), w = h * 16 / 9;
      const ImVec2 p0(r0.x + st(12), my - h * 0.5f), p1(p0.x + w, p0.y + h);
      d->AddRectFilled(ImVec2(p0.x - st(1.5f), p0.y - st(1.5f)), ImVec2(p1.x + st(1.5f), p1.y + st(1.5f)), IM_COL32(250, 246, 234, 255));
      d->AddRectFilled(p0, p1, IM_COL32(40, 40, 32, 255));
      if (const ExtraPicture* p = ExFilmPicture(ex_films_[size_t(i)], false)) ExDraw(d, *p, p0, p1, false);
      const int seen = ExSeen(film);
      if (seen > 0) {
        d->AddRectFilled(ImVec2(p0.x, p1.y - st(4)), p1, IM_COL32(0, 0, 0, 150));
        d->AddRectFilled(ImVec2(p0.x, p1.y - st(4)), ImVec2(p0.x + w * std::min(1.0f, float(seen) / float(std::max(1, film.seconds))), p1.y), kit::kStamp);
      }
      const float x = p1.x + st(13), end = r1.x - st(12);
      const ImU32 ink = on ? kit::kCream : kit::paper::kInk, soft = on ? IM_COL32(241, 234, 211, 220) : kit::paper::kInk2;
      const std::string time = ExTime(film.seconds);
      float tx = end - kit::TextWidth(f.typed, st(12.5f), time);
      GfxTyped(d, st(11.2f), end, my + st(11), soft, time, 0, true);
      if (seen < 0) {  // seen to its end
        const ImVec2 c(end - st(8), my - st(9));
        d->AddCircleFilled(c, st(7.5f), on ? kit::kCream : kit::paper::kGreen);
        const ImU32 mark = on ? kit::kGreen : kit::kCream;
        d->AddLine(ImVec2(c.x - st(3.4f), c.y), ImVec2(c.x - st(0.8f), c.y + st(2.8f)), mark, st(1.7f));
        d->AddLine(ImVec2(c.x - st(0.8f), c.y + st(2.8f)), ImVec2(c.x + st(3.8f), c.y - st(2.8f)), mark, st(1.7f));
      }
      const float room = end - x - (seen < 0 ? st(22) : 0), size = std::max(st(13), NpFit(f.ui_bold, st(16), film.title, room));
      GfxText(d, f.ui_bold, size, x, my - st(9), ink, GfxCut(f.ui_bold, size, film.title, room));
      GfxTyped(d, st(11.2f), x, my + st(11), soft, ExMade(film), tx - x - st(10));
    });

    // ---- the chosen one on the canvas
    const int film = ex_films_[size_t(ex_row_)];
    const FilmOf& t = kFilms[film];
    const ImVec2 c0 = st.P(500, 141), c1 = st.P(1237, 556);
    d->AddRectFilled(ImVec2(c0.x - st(2), c0.y + st(3)), ImVec2(c1.x + st(2), c1.y + st(8)), IM_COL32(0, 0, 0, 90), st(3));
    d->AddRectFilled(c0, c1, IM_COL32(16, 17, 12, 255));
    const ImVec2 p0(c0.x + st(7), c0.y + st(7)), p1(c1.x - st(7), c1.y - st(7));
    if (const ExtraPicture* p = ExFilmPicture(film, true)) {
      if (p->w >= 440) {
        ExDraw(d, *p, p0, p1, false);
      } else {  // a small one: itself behind it, dimmed, and in the middle no larger than it can bear
        ExDraw(d, *p, p0, p1, false, IM_COL32(74, 76, 66, 255));
        const float w = std::min((p1.x - p0.x) * 0.62f, float(p->w) * 2.6f * st.u), h = w * float(p->h) / float(p->w);
        const ImVec2 m((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
        d->AddRectFilled(ImVec2(m.x - w * 0.5f - st(5), m.y - h * 0.5f - st(5)), ImVec2(m.x + w * 0.5f + st(5), m.y + h * 0.5f + st(5)), IM_COL32(246, 241, 226, 255));
        ExDraw(d, *p, ImVec2(m.x - w * 0.5f, m.y - h * 0.5f), ImVec2(m.x + w * 0.5f, m.y + h * 0.5f), true);
      }
    }
    kit::Fibre(d, p0, p1, st.u, 0.05f);
    const bool over = ImGui::IsMouseHoveringRect(p0, p1);
    const ImVec2 mark((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
    if (*t.archive) {  // YouTube's mark is for YouTube's films
      const float r = st(over ? 37 : 32);
      d->AddCircleFilled(ImVec2(mark.x, mark.y + st(2)), r, IM_COL32(0, 0, 0, 110), 48);
      d->AddCircleFilled(mark, r, IM_COL32(246, 241, 226, 238), 48);
      d->AddCircle(mark, r - st(3.5f), kit::kStamp, 48, st(1.6f));
      d->AddTriangleFilled(ImVec2(mark.x - r * 0.26f, mark.y - r * 0.42f), ImVec2(mark.x + r * 0.48f, mark.y), ImVec2(mark.x - r * 0.26f, mark.y + r * 0.42f), kit::kStamp);
    } else {
      NewsPlayMark(d, mark, st(over ? 58 : 50));
    }
    if (over && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) play = true;
    const float x0 = c0.x, room = c1.x - c0.x;
    const std::string title = Upper(t.title);
    const float cap = PanelCap(kit::GameFont::kHeadline, st(23), title, room);
    kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x0, st.P(0, 581).y - cap * 0.5f), kit::kCream, title);
    GfxText(d, f.ui, st(17), x0, st.P(0, 608).y, kit::kCream, TR(t.about), room);
    const int seen = ExSeen(t);
    const bool by_tube = !*t.archive || !ex_decoders_;
    std::string line = ExMade(t) + " \xC2\xB7 " + ExTime(t.seconds) + " \xC2\xB7 " + (by_tube ? TR("Plays by YouTube") : TR("From the Internet Archive"));
    if (seen > 0) line += " \xC2\xB7 " + TRF("You stopped at {}", ExTime(seen));
    else if (seen < 0) line += std::string(" \xC2\xB7 ") + TR("Watched");
    GfxTyped(d, st(12.5f), x0, st.P(0, 634).y, kit::kGold, line, room);

    std::vector<Cue> cues = {{kit::Button::kA, seen > 0 ? TR("GO ON") : TR("PLAY")}};
    if (seen > 0) cues.push_back({kit::Button::kY, TR("FROM THE START")});
    cues.push_back({kit::Button::kX, TR("PLAY ALL")});
    cues.push_back({kit::Button::kB, TR("BACK")});
    Prompts(d, st, st.P(43, 662), cues, in, 15);
    ex_all_ = in.x;
    if (in.accept || play || in.x) return ExFilmStart(film, std::max(0, seen));
    if (in.y && seen > 0) return ExFilmStart(film, 0);
  }

  // ---- the player
  std::unique_ptr<bf::reborn::media::Film> ex_play_;
  ImTextureData* ex_screen_ = nullptr;
  std::vector<uint8_t> ex_rgba_;
  int ex_film_ = 0, ex_volume_ = 80;
  bool ex_by_tube_ = false, ex_full_ = false, ex_captions_ = false, ex_all_ = false, ex_held_play_ = false, ex_tube_wants_ = true;
  double ex_from_ = 0, ex_seek_ = -1, ex_seek_at_ = 0, ex_touch_ = 0, ex_volume_at_ = -100, ex_ended_at_ = -1, ex_logged_ = 0;
  float ex_bar_ = 1;

  void ExFilmStart(int film, double from) {
    ExFilmEnd(), ex_tune_.reset(), ex_making_.reset();
    const FilmOf& f = kFilms[film];
    ex_film_ = film, ex_ = Extra::kFilm, ex_from_ = from;
    ex_seek_ = ex_ended_at_ = -1, ex_touch_ = ex_logged_ = ImGui::GetTime(), ex_tube_wants_ = true;
    ExFilmBy(!*f.archive || !ex_decoders_);
  }
  void ExFilmBy(bool tube) {
    const FilmOf& f = kFilms[ex_film_];
    ex_by_tube_ = tube, ex_play_.reset();
    REXLOG_INFO("BF extras: \"{}\" by {}", f.title, tube ? "YouTube's player" : "our own player");
    if (tube) return news::VideoBeginAt(ex_from_);
    ex_play_ = std::make_unique<bf::reborn::media::Film>(std::string("https://archive.org/download/") + f.archive, ex_from_);
    ex_play_->volume(ExGain());
  }
  struct FilmNow {
    double at = 0, length = 0, stored = 0;
    bool plays = false, waits = false, ended = false, failed = false;
  };
  FilmNow ExNow() const {
    FilmNow n;
    n.length = kFilms[ex_film_].seconds;
    if (ex_play_) {
      using State = bf::reborn::media::Film::State;
      const State s = ex_play_->state();
      n.at = ex_play_->at(), n.stored = ex_play_->stored();
      if (const double l = ex_play_->length(); l > 0) n.length = l;
      n.plays = ex_play_->wants_to_play(), n.waits = s == State::kOpening || (s == State::kWaiting && n.plays);
      n.ended = s == State::kEnded, n.failed = s == State::kFailed;
    } else {
      const news::VideoTime t = news::VideoNow();
      n.at = t.at;
      if (t.length > 0) n.length = t.length;
      n.failed = news::VideoFailed() || !news::VideoAvailable();
      n.ended = t.state == 0, n.plays = t.state == 1 || t.state == 3 || t.state == -1, n.waits = t.state == 3 || t.state == -1;
    }
    return n;
  }
  void ExFilmEnd() {
    if (ex_ == Extra::kFilm) {
      const FilmNow n = ExNow();
      if (!n.failed && n.at > 0) {
        if (n.ended || n.at > n.length * 0.95) ExSeenKeep(ExName(kFilms[ex_film_]), -1);
        else if (n.at > 8) ExSeenKeep(ExName(kFilms[ex_film_]), int(n.at));
        else settings_.Save();
      }
      if (ex_by_tube_) news::VideoHide();
      ex_ = Extra::kWatch;
    }
    ex_play_.reset(), ex_rgba_ = {};
    if (ex_screen_) load_gone_.push_back(ex_screen_), ex_screen_ = nullptr;
  }
  void ExFilmPlay(bool on) {
    if (ex_play_) ex_play_->play(on);
    else news::VideoPlay(on);
  }
  int ExNext(int step) const {  // the film before or after in the chapter, or -1
    for (int i = 0; i < int(ex_films_.size()); ++i)
      if (ex_films_[size_t(i)] == ex_film_) return i + step >= 0 && i + step < int(ex_films_.size()) ? i + step : -1;
    return -1;
  }
  void ExGo(int row) { ex_row_ = row, ExFilmStart(ex_films_[size_t(row)], std::max(0, ExSeen(kFilms[ex_films_[size_t(row)]]))); }

  void FilmPage(ImDrawList* d, ImGuiIO& io, const Stage& st, Input& in) {
    NotePage("extras_film");
    const kit::Fonts& f = kit::GetFonts();
    const FilmOf& film = kFilms[ex_film_];
    const double time = ImGui::GetTime();
    if (ex_by_tube_ && news::VideoTakeEscape()) in.back = true;  // the view has the keyboard after a click into it
    const bool touched = in.up || in.down || in.left || in.right || in.accept || in.back || in.x || in.y || in.start || in.prev_tab || in.next_tab ||
                         io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || io.MouseWheel != 0 || io.MouseDown[0];
    if (touched) ex_touch_ = time;
    FilmNow n = ExNow();
    if (n.ended && ex_ended_at_ < 0) {
      ex_ended_at_ = time, ExSeenKeep(ExName(film), -1);
      REXLOG_INFO("BF extras: \"{}\" is over", film.title);
    }
    if (!n.ended) ex_ended_at_ = -1;
    if (time - ex_logged_ > 2) {
      ex_logged_ = time;
      REXLOG_INFO("BF extras: at {:.1f} of {:.0f} s{}{}{}{}", n.at, n.length, n.plays ? "" : ", paused", n.waits ? ", waits" : "", n.ended ? ", over" : "",
                  ex_play_ ? fmt::format(", {} pictures shown, {:.0f} s ahead", ex_play_->shown(), n.stored) : std::string());
    }

    // ---- the picture
    bool bar = !ex_full_ || !n.plays || n.waits || n.ended || n.failed || time - ex_touch_ < 3 || ex_grab_[0] || ex_grab_[1];
    ex_bar_ = std::clamp(ex_bar_ + PanelStep(io) * (bar ? 6.0f : -3.0f), 0.0f, 1.0f);
    // Nothing may stand on YouTube's player, so its picture gives way to the bar. A key or the mouse must not do that: the full picture
    // is the whole window at once, and the bar comes back when the film is paused (a click into it does that too) or over.
    if (ex_full_ && ex_by_tube_) bar = !n.plays || n.ended || n.failed, ex_bar_ = bar ? 1.0f : 0.0f;
    const ImVec2 sz = io.DisplaySize;
    const auto Y = [&](float y) { return ex_full_ ? sz.y - st(720 - y) : st.P(0, y).y; };  // the foot follows the window's edge
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(8, 9, 6, ex_full_ ? 255 : 226));
    ImVec2 v0 = st.P(43, 24), v1 = st.P(1237, 574);
    if (ex_full_) v0 = ImVec2(0, 0), v1 = ImVec2(sz.x, ex_by_tube_ && bar ? Y(580) : sz.y);
    {
      const float aspect = ex_play_ && ex_play_->aspect() > 0 ? float(ex_play_->aspect()) : 16.0f / 9, w = v1.x - v0.x, h = v1.y - v0.y;
      if (w / h > aspect) { const float m = (v0.x + v1.x) * 0.5f; v0.x = m - h * aspect * 0.5f, v1.x = m + h * aspect * 0.5f; }
      else { const float m = (v0.y + v1.y) * 0.5f; v0.y = m - w / aspect * 0.5f, v1.y = m + w / aspect * 0.5f; }
    }
    d->AddRectFilled(v0, v1, IM_COL32(0, 0, 0, 255));
    if (ex_play_) {
      int w = 0, h = 0;
      if (ex_play_->picture(ex_rgba_, w, h)) {
        if (ex_screen_ && (ex_screen_->Width != w || ex_screen_->Height != h)) load_gone_.push_back(ex_screen_), ex_screen_ = nullptr;
        if (!ex_screen_) {
          ex_screen_ = ExTextureOf(ex_rgba_, w, h);
        } else {
          std::memcpy(ex_screen_->GetPixels(), ex_rgba_.data(), size_t(w) * size_t(h) * 4);
          if (ex_screen_->Status == ImTextureStatus_OK) ex_screen_->SetStatus(ImTextureStatus_WantUpdates);
        }
      }
      if (ex_screen_) {
        kit::KeepColours keep(d);
        d->AddImage(ex_screen_->GetTexRef(), v0, v1);
      }
    } else if (!ex_held_ && !n.failed) {
      void* hwnd = window_ && window_() ? window_()->GetNativeWindowHandle() : nullptr;
      news::VideoShow(hwnd, UserDir() / "cache", film.tube, v0.x, v0.y, v1.x - v0.x, v1.y - v0.y, sz.x, sz.y, false);
    }
    const ImVec2 mid((v0.x + v1.x) * 0.5f, (v0.y + v1.y) * 0.5f);
    bool again = false, other = false;
    if (n.waits && !n.failed) {  // the leader of a reel, turning
      if (!ex_screen_)
        if (const ExtraPicture* p = ExFilmPicture(ex_film_, true); p && !ex_by_tube_) ExDraw(d, *p, v0, v1, false, IM_COL32(90, 90, 82, 255));
      const float r = st(34), turn = float(std::fmod(time * 1.4, 1.0)) * 6.2831853f;
      d->AddCircleFilled(mid, r + st(9), IM_COL32(8, 9, 6, 190), 48);
      d->AddCircle(mid, r, IM_COL32(241, 234, 211, 90), 48, st(1.6f)), d->AddCircle(mid, r * 0.78f, IM_COL32(241, 234, 211, 60), 48, st(1.2f));
      d->AddLine(ImVec2(mid.x - r, mid.y), ImVec2(mid.x + r, mid.y), IM_COL32(241, 234, 211, 50), 1.0f), d->AddLine(ImVec2(mid.x, mid.y - r), ImVec2(mid.x, mid.y + r), IM_COL32(241, 234, 211, 50), 1.0f);
      d->PathArcTo(mid, r, turn - 1.7f, turn, 24), d->PathStroke(kit::kGreenBright, 0, st(3.4f));
      const std::string words = ex_screen_ ? TR("The next part is coming") : TR("Loading the film");
      const float w = kit::TextWidth(f.ui, st(15), words);
      d->AddRectFilled(ImVec2(mid.x - w * 0.5f - st(12), mid.y + r + st(17)), ImVec2(mid.x + w * 0.5f + st(12), mid.y + r + st(43)), IM_COL32(8, 9, 6, 190), st(3));
      GfxText(d, f.ui, st(15), mid.x - w * 0.5f, mid.y + r + st(30), kit::kCream, words);
    }
    const bool can_tube = ex_play_ && *film.tube && ex_tube_here_;
    if (n.failed) {
      using Why = bf::reborn::media::Film::Why;
      const Why why = ex_play_ ? ex_play_->why() : Why::kNone;
      const std::string words = !ex_play_            ? TR("YouTube does not answer, or does not let this video play here. Check your internet connection and try again.")
                                : why == Why::kNoDecoder ? TR("This system has no decoder for this film.")
                                : why == Why::kNotAFilm  ? TR("The Internet Archive sent something that is not this film. Try again later.")
                                                         : TR("The Internet Archive does not answer. Check your internet connection and try again.");
      const float w = std::min(st(560), v1.x - v0.x - st(60)), h = kit::WrappedHeight(f.ui, st(18), words, w);
      kit::GameText(d, kit::GameFont::kHeadline, st(24), ImVec2(mid.x - w * 0.5f, mid.y - h * 0.5f - st(44)), kit::glass::kRed, TR("THE REEL IS STUCK"));
      kit::Wrapped(d, f.ui, st(18), ImVec2(mid.x - w * 0.5f, mid.y - h * 0.5f), kit::kCream, words, w);
    }
    const int next = ExNext(1), before = ExNext(-1);
    if (n.ended && next >= 0) {  // what comes after it
      const FilmOf& t = kFilms[ex_films_[size_t(next)]];
      const float left = 5 - float(time - ex_ended_at_);
      const ImVec2 q1(v1.x - st(18), v1.y - st(18)), q0(q1.x - st(380), q1.y - st(92));
      if (!ex_by_tube_) {
        d->AddRectFilled(v0, v1, IM_COL32(8, 9, 6, 150));
        GfxSheet(d, st, q0, q1);
        const ImVec2 p0(q0.x + st(9), q0.y + st(9)), p1(p0.x + st(131.5f), q1.y - st(9));
        d->AddRectFilled(p0, p1, IM_COL32(40, 40, 32, 255));
        if (const ExtraPicture* p = ExFilmPicture(ex_films_[size_t(next)], false)) ExDraw(d, *p, p0, p1, false);
        const float x = p1.x + st(12), room = q1.x - x - st(10);
        GfxTyped(d, st(11.5f), x, q0.y + st(20), kit::paper::kRed, ex_all_ ? TRF("Next in {}", std::max(1, int(std::ceil(left)))) : std::string(TR("Next")), room);
        kit::Wrapped(d, f.ui_bold, st(15.5f), ImVec2(x, q0.y + st(32)), kit::paper::kInk, t.title, room);
        if (ImGui::IsMouseHoveringRect(q0, q1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) in.next_tab = true, io.MouseClicked[0] = false;
      }
      if (ex_all_ && left <= 0) in.next_tab = true;
    }
    // A click on the picture stops it and lets it go on.
    if (!ex_by_tube_ && !n.failed && ImGui::IsMouseHoveringRect(v0, ImVec2(v1.x, ex_full_ && ex_bar_ > 0.1f ? std::min(v1.y, Y(580)) : v1.y)) &&
        ImGui::IsMouseClicked(ImGuiMouseButton_Left))
      again = true;
    if (io.MouseWheel != 0) ExVolume(ex_volume_ + (io.MouseWheel > 0 ? 5 : -5));

    // ---- its foot: the name, the place, the buttons
    double place = ex_seek_ >= 0 ? ex_seek_ : n.at;
    if (ex_bar_ > 0) {
      const int first = d->VtxBuffer.Size;
      if (ex_full_ && !ex_by_tube_) d->AddRectFilledMultiColor(ImVec2(0, Y(520)), sz, IM_COL32(6, 7, 4, 0), IM_COL32(6, 7, 4, 0), IM_COL32(6, 7, 4, 235), IM_COL32(6, 7, 4, 235));
      const float x0 = st.P(43, 0).x, x1 = st.P(1237, 0).x, ty = Y(597), sy = Y(630);
      const std::string made = ExMade(film);
      const float vx = x1 - st(150), mw = std::min(st(330), kit::TextWidth(f.typed, st(14), made)), mx = vx - st(26);
      const std::string title = Upper(film.title);
      const float cap = PanelCap(kit::GameFont::kHeadline, st(18), title, mx - mw - st(24) - x0);
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x0, ty - cap * 0.5f), kit::kCream, title);
      GfxTyped(d, st(12.5f), mx, ty, kit::kGold, made, mw, true);
      ExVolumeBar(d, io, st, vx, ty, st(150));
      const std::string at = ExTime(place), all = ExTime(n.length);
      const float tw = std::max(kit::TextWidth(f.typed, st(14.6f), at), kit::TextWidth(f.typed, st(14.6f), all)) + st(14);
      GfxTyped(d, st(13), x0, sy, kit::kCream, at), GfxTyped(d, st(13), x1, sy, kit::kCream, all, 0, true);
      float to = 0;
      const double length = std::max(1.0, n.length);
      if (ExSlide(d, io, st, ImVec2(x0 + tw, sy), ImVec2(x1 - tw, sy), float(place / length), float((n.at + n.stored) / length), 0, true, to))
        ex_seek_ = to * length, ex_seek_at_ = 0;
      std::vector<Cue> cues;
      if (n.failed) cues.push_back({kit::Button::kA, TR("TRY AGAIN")});
      else cues.push_back({kit::Button::kA, n.ended ? TR("PLAY AGAIN") : n.plays ? TR("PAUSE") : TR("GO ON")});
      if (n.failed && can_tube) cues.push_back({kit::Button::kStart, TR("PLAY IT ON YOUTUBE")});
      if (!n.failed) {
        cues.push_back({kit::Button::kDpad, TR("10 SECONDS"), "Left"});
        cues.push_back({kit::Button::kDpadUp, TR("VOLUME"), "Up"});
        cues.push_back({kit::Button::kY, ex_full_ ? TR("SMALLER") : TR("FULL PICTURE")});
        if (ex_by_tube_) cues.push_back({kit::Button::kX, ex_captions_ ? TR("NO CAPTIONS") : TR("CAPTIONS")});
      }
      if (before >= 0) cues.push_back({kit::Button::kLB, TR("BEFORE")});
      if (next >= 0) cues.push_back({kit::Button::kRB, TR("NEXT")});
      cues.push_back({kit::Button::kB, TR("BACK")});
      Prompts(d, st, ImVec2(x0, Y(662)), cues, in, 15);
      FadeFrom(d, first, ex_bar_);
    }
    if (time - ex_volume_at_ < 1.2 && ex_bar_ < 1) {
      const std::string t = std::to_string(ex_volume_) + "%";
      GfxTyped(d, st(16), v1.x - st(24), v0.y + st(28), kit::kCream, t, 0, true);
    }

    // ---- what was pressed
    if (in.back) {
      if (ex_full_) return void(ex_full_ = false);
      ex_all_ = false;
      return ExFilmEnd();
    }
    if (in.next_tab && next >= 0) return ExGo(next);
    if (in.prev_tab && before >= 0) return ExGo(before);
    if (n.failed) {
      if (in.start && can_tube) other = true;
      if (in.accept) return ExFilmStart(ex_film_, ex_from_);
      if (other) ExFilmBy(true);
      return;
    }
    if (in.y) ex_full_ = !ex_full_;
    if (in.x && ex_by_tube_) ex_captions_ = !ex_captions_, news::VideoCaptions(ex_captions_);
    if (in.up || in.down) ExVolume(ex_volume_ + (in.up ? 5 : -5));
    if (in.accept || again) {
      if (n.ended) ex_play_ ? ex_play_->play(true) : (news::VideoSeek(0), news::VideoPlay(true));
      else ExFilmPlay(!n.plays);
    }
    if (in.left || in.right) ex_seek_ = std::clamp(place + (in.right ? 10 : -10), 0.0, std::max(0.0, n.length - 1)), ex_seek_at_ = time;
    if (ex_seek_ >= 0 && time - ex_seek_at_ > 0.3) {  // several presses are one jump
      REXLOG_INFO("BF extras: from {:.1f} to {:.1f} s", n.at, ex_seek_);
      if (ex_play_) ex_play_->seek(ex_seek_);
      else news::VideoSeek(ex_seek_);
      ex_seek_ = -1;
    }
    // YouTube's player begins with its own volume.
    if (ex_by_tube_ && ex_tube_wants_ && n.at > 0 && !n.waits) ex_tube_wants_ = false, news::VideoVolume(int(std::lround(ExGain() * 100))), news::VideoCaptions(ex_captions_);
  }

  // ---- all of it
  void ExtrasPage(ImDrawList* d, ImGuiIO& io, Input in) {
    const Stage st = StageOf(io);
    MenuBackdrop(d, io.DisplaySize, st);
    if (in.start) in.accept = false;  // Menu is A as well on most pages (OnDraw)
    if (ex_ == Extra::kFilm) return FilmPage(d, io, st, in);
    if (ex_ == Extra::kPicture) return PicturePage(d, io, st, in);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    const bool edit = MenuChrome(d, io, st, status, online_ok);
    MenuFoot(d, st);
    if (ex_ == Extra::kWatch) WatchPage(d, io, st, in);
    else if (ex_ == Extra::kGallery) GalleryPage(d, io, st, in);
    else if (ex_ == Extra::kMusic) MusicPage(d, io, st, in);
    else ReadPage(d, io, st, in);
    if (edit || in.view) return BeginAccount(false);  // View is the soldier card's "Edit", as on the other pages
    if (in.back && ex_ != Extra::kFilm && ex_ != Extra::kPicture)
      BackToMenu(ex_ == Extra::kGallery ? kRowGallery : ex_ == Extra::kMusic ? kRowMusic : ex_ == Extra::kRead ? kRowRead : kRowWatch, MainRowOf("CUSTOM MATCH"));
  }
