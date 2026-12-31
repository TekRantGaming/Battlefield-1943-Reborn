  // The loading screen before the main menu (docs/r2d/main-menu.md): pictures of the game, one after another, until the beach
  // behind the menu stands. It is up at the program's start and from the end of a match on, so that the menu is never seen
  // half made. A part of Reborn's menu class, after menu_scene_page.inc.

  struct LoadingSlide {
    const char* key;     // what the settings remember it by
    const char* file;    // data/loading/<file>.jpg, a picture of the game itself
    const char* kicker;  // the small line above
    const char* title;
    const char* text;
    const char *where, *where_2;  // the way there in the menu, or null
    float x, y;    // what stays in the picture where the window is not 16:9, 0 to 1
    float dx, dy;  // which way the camera drifts
  };
#include <bf/reborn/menu/loading_slides.inc>
  static constexpr int kSlideCount = int(std::size(kSlides));

  // ---- which card: the one that was seen least, in the order of the list. So a new one comes first, and what somebody uses
  // already comes later. The settings keep it as "key:times ...".
  std::array<int, kSlideCount> card_seen_{};
  bool cards_read_ = false, cards_new_ = false;
  std::vector<int> cards_back_;  // those seen since the screen came up, for the way back
  Page card_page_ = Page::kIntro;
  static int CardOf(std::string_view key) {
    for (int i = 0; i < kSlideCount; ++i)
      if (key == kSlides[i].key) return i;
    return -1;
  }
  void CardsRead() {
    if (std::exchange(cards_read_, true)) return;
    std::istringstream in(settings_.Get("loading_cards", ""));
    for (std::string one; in >> one;)
      if (const size_t at = one.find(':'); at != std::string::npos)
        if (const int i = CardOf(std::string_view(one).substr(0, at)); i >= 0) card_seen_[size_t(i)] = std::clamp(std::atoi(one.c_str() + at + 1), 0, 1000);
  }
  void CardsKeep() {
    if (!std::exchange(cards_new_, false) || bf::reborn::split_screen::second()) return;
    std::string all;
    for (int i = 0; i < kSlideCount; ++i)
      if (card_seen_[size_t(i)]) all += fmt::format("{}{}:{}", all.empty() ? "" : " ", kSlides[i].key, card_seen_[size_t(i)]);
    settings_.values["loading_cards"] = all, settings_.Save();
  }
  int CardNext(int but) {
    CardsRead();
    int best = -1;
    for (int i = 0; i < kSlideCount; ++i)
      if (i != but && (best < 0 || card_seen_[size_t(i)] < card_seen_[size_t(best)])) best = i;
    return best;
  }
  void CardSeen(int i) {
    if (i >= 0) CardsRead(), ++card_seen_[size_t(i)], cards_new_ = true;
  }
  // Somebody was on its page or in its match: they know it, and it waits until the others have come once more.
  void CardUsed(std::string_view key) {
    CardsRead();
    const int i = CardOf(key), most = *std::max_element(card_seen_.begin(), card_seen_.end());
    if (i >= 0 && card_seen_[size_t(i)] <= most) card_seen_[size_t(i)] = most + 1, cards_new_ = true;
  }
  void CardsWatch() {
    if (page_ == card_page_ || first_on_ || FitOn()) return;  // (the first start and the test of the settings open pages of their own)
    card_page_ = page_;
    switch (page_) {
      case Page::kServers: CardUsed("browser"); break;
      case Page::kOffline: CardUsed("offline"); break;
      case Page::kPrivateMatch: CardUsed("custom"); break;
      case Page::kSplitScreen: CardUsed("split"); break;
      case Page::kStats: CardUsed("stats"); break;
      case Page::kBenchmark: CardUsed("benchmark"); break;
      case Page::kSettings: CardUsed("setup"); break;
      default: return;
    }
    if (page_ != Page::kSettings) CardsKeep();
  }

  // ---- the pictures: read beside the menu's thread, each with a texture of its own that goes when the menu is there ----
  struct LoadingRead {
    std::atomic<bool> done{false};
    std::vector<uint8_t> rgba;
    int w = 0, h = 0;
  };
  struct LoadingArt {
    int slide = -1;
    fs::path file;
    std::shared_ptr<LoadingRead> read;
    ImTextureData* texture = nullptr;
    double at = -1;  // since when it is seen
  };
  LoadingArt load_now_, load_next_, load_last_;
  std::vector<ImTextureData*> load_gone_;

  // Four times the size each way, with the curve through the points (Catmull and Rom): the game's own pictures of its maps are
  // 512 x 256, and stretched over a window by the card alone they show its squares.
  static void Enlarge(LoadingRead& r) {
    constexpr int k = 4;
    const int w = r.w, h = r.h, bw = w * k, bh = h * k;
    float curve[k][4];
    for (int i = 0; i < k; ++i) {
      const float t = (float(i) + 0.5f) / k + (i < k / 2 ? 0.5f : -0.5f), t2 = t * t, t3 = t2 * t;
      curve[i][0] = 0.5f * (-t3 + 2 * t2 - t), curve[i][1] = 0.5f * (3 * t3 - 5 * t2 + 2);
      curve[i][2] = 0.5f * (-3 * t3 + 4 * t2 + t), curve[i][3] = 0.5f * (t3 - t2);
    }
    const auto from = [](int i) { return i / k - (i % k < k / 2 ? 2 : 1); };  // the first of the four points
    std::vector<float> wide(size_t(bw) * size_t(h) * 3);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < bw; ++x)
        for (int c = 0; c < 3; ++c) {
          float v = 0;
          for (int j = 0; j < 4; ++j) v += curve[x % k][j] * r.rgba[(size_t(y) * size_t(w) + size_t(std::clamp(from(x) + j, 0, w - 1))) * 4 + size_t(c)];
          wide[(size_t(y) * size_t(bw) + size_t(x)) * 3 + size_t(c)] = v;
        }
    std::vector<uint8_t> out(size_t(bw) * size_t(bh) * 4, 255);
    for (int y = 0; y < bh; ++y)
      for (int x = 0; x < bw; ++x)
        for (int c = 0; c < 3; ++c) {
          float v = 0;
          for (int j = 0; j < 4; ++j) v += curve[y % k][j] * wide[(size_t(std::clamp(from(y) + j, 0, h - 1)) * size_t(bw) + size_t(x)) * 3 + size_t(c)];
          out[(size_t(y) * size_t(bw) + size_t(x)) * 4 + size_t(c)] = uint8_t(std::clamp(v + 0.5f, 0.0f, 255.0f));
        }
    r.rgba = std::move(out), r.w = bw, r.h = bh;
  }
  static void ReadSlide(LoadingArt& a, int slide) {
    ReadArt(a, ExecutableDir() / "data" / "loading" / (std::string(kSlides[slide].file) + ".jpg"));
    a.slide = slide;
  }
  static void ReadArt(LoadingArt& a, const fs::path& path) {
    a = {};
    a.file = path;
    a.read = std::make_shared<LoadingRead>();
    std::thread([read = a.read, file = path] {
      std::ifstream f(file, std::ios::binary);
      const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
      if (!bytes.empty()) read->rgba = DecodePicture(bytes.data(), bytes.size(), read->w, read->h);
      if (!read->rgba.empty() && read->w <= 1024) Enlarge(*read);
      if (read->rgba.empty()) REXLOG_WARN("BF loading: no picture {}", file.string());
      read->done.store(true, std::memory_order_release);
    }).detach();
  }
  // True once it can be drawn.
  static bool SlideReady(LoadingArt& a) {
    if (a.texture) return true;
    if (!a.read || !a.read->done.load(std::memory_order_acquire) || a.read->rgba.empty()) return false;
    a.texture = IM_NEW(ImTextureData)();
    a.texture->Create(ImTextureFormat_RGBA32, a.read->w, a.read->h);
    std::memcpy(a.texture->GetPixels(), a.read->rgba.data(), a.read->rgba.size());
    ImGui::RegisterUserTexture(a.texture);
    a.read->rgba = {};
    return true;
  }
  void DropSlide(LoadingArt& a) {
    if (a.texture) load_gone_.push_back(a.texture);
    a = {};
  }
  // Each frame, before anything is drawn: a texture goes in the frame after the last one that showed it.
  void LoadingTick() {
    JoinTick();
    for (size_t i = 0; i < load_gone_.size();) {
      ImTextureData* t = load_gone_[i];
      if (t->TexID == ImTextureID_Invalid) {
        ImGui::UnregisterUserTexture(t);
        t->DestroyPixels();
        IM_DELETE(t);
        load_gone_.erase(load_gone_.begin() + std::ptrdiff_t(i));
        continue;
      }
      t->WantDestroyNextFrame = true;
      t->SetStatus(ImTextureStatus_WantDestroy);
      ++t->UnusedFrames;
      ++i;
    }
    if (!load_drawn_ && load_now_.slide >= 0) DropSlide(load_now_), DropSlide(load_next_), DropSlide(load_last_), load_bar_ = 0, cards_back_.clear(), CardsKeep();
    CardsWatch();
    load_drawn_ = false;
  }
  bool load_drawn_ = false;
  bool load_asked_ = false, load_back_ = false;  // a button asks for the other card; it is the one before
  double load_server_gone_ = -1, load_blocked_at_ = -1;
  bool load_match_over_ = false;
  std::string load_told_;  // why the match ended, for as long as the loading screen is up
  double load_words_at_ = -1, load_shown_at_ = -1;

  // ---- when it is up ----
  enum class Loading { kDue, kUp, kGoes, kOver };
  Loading loading_ = Loading::kDue;
  bool load_stood_ = false;     // the beach was behind this menu: once it is gone, the next menu waits for it again
  bool load_by_scene_ = false;  // it goes over into the beach; else into the picture that is kept
  bool load_home_ = false;      // the main menu was up in the last frame
  double load_since_ = -1, load_goes_at_ = -1, load_over_at_ = 0;
  float load_over_ = 0, load_bar_ = 0;
  // Of the first start (setup_page.inc): how far the bar is (below 0: it goes by the beach), from where on the beach's part
  // of it begins, and whether a box stands over the pictures, which has a bar of its own.
  float load_want_ = -1, load_base_ = 0, load_beach_ = 0;
  bool load_panel_ = false;
  bool load_hold_ = false;  // no other picture now: the frames are measured (preset_test.inc)
  static constexpr double kLoadingLongest = 60, kArtLongest = 12;  // seconds: too long to be Automatic's choice; and nobody waits longer for the letters

  static constexpr double kUnseenLongest = 6;
  double load_unseen_ = 0;  // seconds since the beach stands without being on the window

  bool SceneComes() {
    if (load_unseen_ > kUnseenLongest) return false;  // (nor is it waited for again)
    if (load_blocked_at_ >= 0 && ImGui::GetTime() - load_blocked_at_ > 1.5) return false;
    return SceneKind() == bf::reborn::menu_scene::Kind::kLive && bf::reborn::menu_scene::expected() && ShadersPreparedForPlay() &&
           settings_.Get("launcher_setup", "") == "done";
  }
  // At a first start the game's own letters, names of ranks and paper are still being taken out of the player's files, for some
  // seconds: a menu before that has stand ins. In every mode of the background. (The letters are the last of it.)
  bool OwnArtComes() {
    static bool there = bf::reborn::menu_scene::mine();
    if (!there) there = kit::NoGameArt() || (kit::GameFontReady(kit::GameFont::kHeadline) && career::RankName(1) != TRF("Rank {}", 1));
    return !there && ImGui::GetTime() - load_since_ < kArtLongest;
  }
  bool LoadingWaits() { return OwnArtComes() || SceneComes(); }
  // Each frame, whatever page is up.
  void LoadingWatch(int stage) {
    namespace scene = bf::reborn::menu_scene;
    LoadingTick();
    if (page_ != Page::kLeaving && !bf::reborn::split_screen::second() && MenuDriverCutOff()) {
      open_ = true, page_ = Page::kLeaving, leaving_at_ = MenuTime(), lost_ = false;
      REXLOG_INFO("BF loading: the connection ended: the loading screen at once");
    }
    const bool home = open_ && WaitPage(page_);
    // A match runs: nothing of the main menu lies over it, whichever way led there, and no news is left open in it.
    const bool match = stage == 5 && !scene::mine() && benchmark::PhaseNow() == benchmark::Phase::kIdle;
    if (news_open_ && (match || page_ == Page::kJoining)) CloseNews("a match begins");
    if (match && open_ && (page_ == Page::kHome || page_ == Page::kMain)) {
      REXLOG_WARN("BF loading: the main menu over a match: its pause instead");
      ShowPause();
    }
    // The server of a match of one's own ended before the join to it was through: the page says so. It went on with "Starting
    // the game" for good, as the game cannot sign in to that server's backend any more. (4 s: a server may start again.)
    if (page_ != Page::kJoining || failed_ || !pm_hosting_ || !pm_joining_ || PrivateMatchRuns()) load_server_gone_ = -1;
    else if (load_server_gone_ < 0) load_server_gone_ = ImGui::GetTime();
    else if (ImGui::GetTime() - load_server_gone_ > 4) {
      failed_ = load_match_over_ = true;
      REXLOG_WARN("BF loading: our own server ended during the join to it: the join is given up");
    }
    if (load_match_over_ && page_ != Page::kJoining) {  // back from it: nothing is hosted any more
      load_match_over_ = false;
      if (pm_hosting_ && !PrivateMatchRuns()) EndPrivateMatch();
    }
    // No beach comes beside a match that is hosted. (Its last moments after the way back are no reason.)
    if (!home || !pm_hosting_) load_blocked_at_ = -1;
    else if (load_blocked_at_ < 0) load_blocked_at_ = ImGui::GetTime();
    // (Stage 6 is a join that failed. It lasts, so only its page counts: over the menu it would begin the screen anew each frame.)
    if ((stage >= 4 && stage != 6) || page_ == Page::kJoining || page_ == Page::kLeaving || benchmark::PhaseNow() != benchmark::Phase::kIdle) loading_ = Loading::kDue;
    if (scene::stands()) load_stood_ = true;
    // Only on the way into the menu: a beach that goes while somebody is in it leaves its kept picture, and comes back over that.
    const bool enters = home && !load_home_;
    load_home_ = home;
    if (enters && loading_ == Loading::kOver && load_stood_ && !scene::stands() && SceneComes()) loading_ = Loading::kDue;
    // How long it takes on this PC, for the bar, and whether that is too long to be the choice of Automatic.
    if (const double took = scene::took(); took > 0) {
      const int slow = took > kLoadingLongest ? std::atoi(settings_.Get("menu_scene_slow", "0").c_str()) + 1 : 0;
      settings_.values["menu_scene_seconds"] = fmt::format("{:.1f}", took), settings_.values["menu_scene_slow"] = std::to_string(slow);
      settings_.Save();
      if (slow == 2) REXLOG_INFO("BF loading: the beach took more than {} s twice: Automatic shows its picture from the next start on", kLoadingLongest);
    }
    static const bool told = [this] { return scene::expect(std::atof(settings_.Get("menu_scene_seconds", "20").c_str())), true; }();
    (void)told;
  }
  void LoadingGoes(bool by_scene, const char* why) {
    const double now = ImGui::GetTime();
    loading_ = Loading::kGoes, load_by_scene_ = by_scene, load_goes_at_ = now;
    load_stood_ = by_scene;
    REXLOG_INFO("BF loading: the main menu after {:.1f} s: {}", now - load_since_, why);
  }
  // How much of the main menu's window it has: 1 all of it, and nothing of the menu is drawn; 0 none.
  float LoadingOver() {
    namespace scene = bf::reborn::menu_scene;
    const double now = ImGui::GetTime();
    if (loading_ == Loading::kDue) {
      load_since_ = now;
      if (OwnArtComes() || (SceneComes() && scene::shown() < 1)) loading_ = Loading::kUp, load_over_ = 1;
      else if (load_now_.slide >= 0) load_over_ = 1, LoadingGoes(false, "nothing to wait for");  // out of the leaving page
      else loading_ = Loading::kOver;
    }
    if (loading_ == Loading::kUp) {
      if (scene::shown() > 0 && !OwnArtComes()) LoadingGoes(true, "the beach stands");
      else if (!LoadingWaits()) LoadingGoes(false, "nothing left to wait for");
      // It stands, and its picture does not come to the window. Until 31 December 2026 this was waited for without an end: on a
      // player's Radeon RX 6700 XT every start but the first never reached the menu.
      if (!scene::stands() || scene::shown() > 0) load_unseen_ = 0;
      else load_unseen_ += std::min(double(ImGui::GetIO().DeltaTime), 0.1);
      if (loading_ == Loading::kUp && load_unseen_ > kUnseenLongest) LoadingGoes(false, "the beach stands and cannot be seen");
      // What is said about a join that failed is still there when the menu is.
      if (!menu_error_.empty() && now - menu_error_at_ < 8) menu_error_at_ = now;
    }
    if (loading_ == Loading::kGoes) {
      const double t = now - load_goes_at_;
      const float left = load_by_scene_ && t < 4 ? 1 - scene::shown() : 1 - float(std::clamp((load_by_scene_ ? t - 4 : t) / 0.6, 0.0, 1.0));
      load_over_ = std::min(load_over_, left);
      if (load_over_ <= 0) loading_ = Loading::kOver;
    }
    if (loading_ != Loading::kOver) load_over_at_ = now;
    return loading_ == Loading::kOver ? 0.0f : load_over_;
  }

  // The pages that nobody sees before the menu is ready. (The benchmark's stand at once: its results are waited for.)
  static bool WaitPage(Page p) {
    switch (p) {
      case Page::kHome: case Page::kMain: case Page::kStats: case Page::kMedals: case Page::kOldStats: case Page::kAchievements:
      case Page::kUnlockables: case Page::kLeaderboards: case Page::kFriends: case Page::kPrivateMatch: case Page::kHelp: case Page::kSplitScreen:
      case Page::kControls: case Page::kCredits: case Page::kProjects: case Page::kReport: case Page::kServers:
      case Page::kSettings: case Page::kOffline: case Page::kExtras: return true;
      default: return false;
    }
  }
  // Whether the scene, or its kept picture, is behind the page that is drawn now: never over a match.
  bool SceneryHere() {
    return (WaitPage(page_) || page_ == Page::kBenchmark || page_ == Page::kBenchmarkResults) && MenuDriverStage() != 5 &&
           !bf::reborn::menu_scene::mine() && !bf::reborn::split_screen::second() && settings_.Get("launcher_setup", "") == "done" &&
           SceneKind() != bf::reborn::menu_scene::Kind::kOff;
  }
  template <class Pages>
  void AfterLoading(ImDrawList* d, ImGuiIO& io, Input& in, Pages&& draw) {
    const bool here = !first_on_ && !FitOn() && WaitPage(page_) && !(page_ == Page::kOldStats && old_setup_) && MenuDriverStage() != 5 && !bf::reborn::split_screen::second();
    const float over = here ? LoadingOver() : 0.0f;
    if (over < 1) draw(over > 0 ? Input{} : in);
    if (!here) return;
    if (over > 0) LoadingPage(d, io, over, in, (load_told_.empty() ? "" : load_told_ + " \xC2\xB7 ") + (load_base_ > 0 ? TR("Going ashore") : TR("Preparing the main menu")));
    if (over > 0 && prep_steps_) PrepSteps(d, io, 3, load_beach_, "", load_told_, over);  // the last of the first start's steps (setup_page.inc)
    if (over <= 0) load_told_.clear(), load_base_ = 0, prep_steps_ = prep_first_ = false;
  }

  // ---- the page ----
  void SlidePicture(ImDrawList* d, ImVec2 sz, LoadingArt& a, double now, float alpha) {
    if (a.slide < 0) return;
    const LoadingSlide& s = kSlides[a.slide];
    DrawArt(d, sz, a, now, alpha, s.x, s.y, s.dx, s.dy);
  }
  // (x, y): what stays in the picture where the window has another shape; (dx, dy): the way it drifts.
  static void DrawArt(ImDrawList* d, ImVec2 sz, LoadingArt& a, double now, float alpha, float x, float y, float dx, float dy) {
    if (alpha <= 0 || !SlideReady(a)) return;
    if (a.at < 0) a.at = now;
    const float t = float(1 - std::exp(-(now - a.at) / 9.0));  // it drifts, slower and slower, and never stands
    const float box = sz.x / std::max(1.0f, sz.y), pic = float(a.texture->Width) / float(a.texture->Height), zoom = 1.05f + 0.07f * t;
    const float w = (pic > box ? box / pic : 1.0f) / zoom, h = (pic > box ? 1.0f : pic / box) / zoom;
    const float cx = std::clamp(x + dx * 0.03f * (t - 0.5f), w * 0.5f, 1 - w * 0.5f), cy = std::clamp(y + dy * 0.03f * (t - 0.5f), h * 0.5f, 1 - h * 0.5f);
    d->AddImage(a.texture->GetTexRef(), ImVec2(0, 0), sz, ImVec2(cx - w * 0.5f, cy - h * 0.5f), ImVec2(cx + w * 0.5f, cy + h * 0.5f),
                IM_COL32(255, 255, 255, int(255 * alpha)));
  }

  // The way to it in the menu, a small label for each step.
  static void CardWhere(ImDrawList* d, const Stage& st, ImVec2 at, const LoadingSlide& s, float words) {
    const kit::Fonts& f = kit::GetFonts();
    const auto ink = [&](ImU32 c) { return Faded(c, words); };
    const float size = st(12.5f), h = st(21), pad = st(8);
    float x = at.x;
    for (const char* step : {s.where, s.where_2}) {
      if (!step) continue;
      if (x > at.x) {
        d->AddTriangleFilled(ImVec2(x + st(6), at.y + h * 0.5f - st(4)), ImVec2(x + st(11), at.y + h * 0.5f), ImVec2(x + st(6), at.y + h * 0.5f + st(4)), ink(kit::kGold));
        x += st(17);
      }
      const std::string name = s.where_2 ? Upper(TR(step)) : std::string(TR(step));
      const float w = kit::SpacedWidth(f.typed, size, name, st(0.6f)) + 2 * pad;
      d->AddRectFilled(ImVec2(x, at.y), ImVec2(x + w, at.y + h), ink(IM_COL32(16, 18, 12, 190)), st(3));
      d->AddRect(ImVec2(x, at.y), ImVec2(x + w, at.y + h), ink(IM_COL32(241, 234, 211, 60)), st(3), 0, 1.0f);
      kit::Spaced(d, f.typed, size, ImVec2(x + pad, at.y + st(3.5f)), ink(kit::kGold), name, st(0.6f));
      x += w;
    }
  }

  void LoadingPage(ImDrawList* d, ImGuiIO& io, float over, Input& in, const std::string& status, bool words_too = true) {
    kit::KeepColours keep(d);  // no season's colours here
    load_drawn_ = true;
    if (load_shown_at_ < 0) load_shown_at_ = ImGui::GetTime();
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const ImVec2 sz = io.DisplaySize;
    const double now = ImGui::GetTime();
    constexpr double kEach = 7.5, kCross = 1.3;
    const int first = d->VtxBuffer.Size;
    const auto ease = [](double t) { t = std::clamp(t, 0.0, 1.0); return float(t * t * (3 - 2 * t)); };
    // ---- which card, and the next one read while this one is seen
    if (load_now_.slide < 0) ReadSlide(load_now_, CardNext(-1)), CardSeen(load_now_.slide);
    if (load_next_.slide < 0 && load_now_.at >= 0 && !load_hold_) ReadSlide(load_next_, CardNext(load_now_.slide)), load_asked_ = false;
    const bool crossing = load_last_.slide >= 0 && now - load_now_.at < kCross;
    if (!crossing && load_last_.slide >= 0) DropSlide(load_last_);
    if ((in.left || in.prev_tab) && !crossing && !load_hold_ && !cards_back_.empty()) {
      DropSlide(load_next_), ReadSlide(load_next_, cards_back_.back()), cards_back_.pop_back();
      load_asked_ = load_back_ = true;
    } else if (in.right || in.next_tab) {
      load_asked_ = true;
    }
    if (!crossing && !load_hold_ && over >= 1 && load_now_.at >= 0 && (load_asked_ || now - load_now_.at > kEach) && SlideReady(load_next_)) {
      if (!std::exchange(load_back_, false)) cards_back_.push_back(load_now_.slide), CardSeen(load_next_.slide);
      load_last_ = std::move(load_now_), load_now_ = std::move(load_next_), load_next_ = {};
      load_now_.at = now, load_asked_ = false;
    }
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(9, 10, 8, 255));
    SlidePicture(d, sz, load_last_, now, 1);
    const bool there = SlideReady(load_now_);
    if (there && load_now_.at < 0) load_now_.at = now;
    const float in_now = there ? ease((now - load_now_.at) / (load_last_.slide >= 0 ? kCross : 0.7)) : 0;
    SlidePicture(d, sz, load_now_, now, in_now);
    // ---- shaded where words stand
    const auto shade = [](int a) { return IM_COL32(9, 10, 7, a); };
    const bool notice = prep_steps_ && prep_first_ && !load_panel_;  // its letters at the top want a deeper one
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(sz.x, st.P(0, notice ? 175 : 130).y), shade(notice ? 215 : 150), shade(notice ? 215 : 90), shade(0), shade(0));
    d->AddRectFilledMultiColor(ImVec2(0, st.P(0, 380).y), sz, shade(0), shade(0), shade(225), shade(225));
    if (!load_panel_) d->AddRectFilledMultiColor(ImVec2(0, st.P(0, 380).y), ImVec2(st.P(760, 0).x, sz.y), shade(0), shade(0), shade(0), shade(120));
    // At a first start the game's own logo and letters take a few seconds: everything written waits for them, not for long.
    if (load_words_at_ < 0 && (kit::GameFontReady(kit::GameFont::kHeadline) || now - load_shown_at_ > 6)) load_words_at_ = now;
    if (load_words_at_ >= 0) {
      const int brand = d->VtxBuffer.Size;
      kit::Brand(d, st.P(35, 29), st.u);
      FadeFrom(d, brand, ease((now - load_words_at_) / 0.5));
    }
    // ---- what the picture shows
    if (there) {
      const LoadingSlide& s = kSlides[load_now_.slide];
      const float words = load_words_at_ < 0 ? 0 : ease((now - std::max(load_now_.at + 0.25, load_words_at_)) / 0.7), rise = st(10) * (1 - words);
      const auto ink = [&](ImU32 c) { return Faded(c, words); };
      const std::string text = TR(s.text), title = Upper(TR(s.title)), kicker = Upper(TR(s.kicker));
      const float x = st.P(48, 0).x, room = st(700), high = kit::WrappedHeight(f.ui, st(18), text, room);
      const float y3 = st.P(0, 617).y + rise, y2 = (s.where ? y3 - st(11) : st.P(0, 632).y + rise) - high;
      float cap = st(38);
      if (const float w = kit::GameTextWidth(kit::GameFont::kHeadline, cap, title); w > st(760)) cap *= st(760) / w;
      const float y1 = y2 - st(16) - cap, y0 = y1 - st(26);
      if (words_too) {
      d->AddRectFilled(ImVec2(x, y0 + st(1)), ImVec2(x + st(3), y0 + st(14)), ink(kit::kStamp));
      kit::Spaced(d, f.typed, st(13), ImVec2(x + st(11), y0), ink(kit::kGold), kicker, st(1.6f));
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x + st(2), y1 + st(2.5f)), ink(IM_COL32(0, 0, 0, 150)), title);
      kit::GameText(d, kit::GameFont::kHeadline, cap, ImVec2(x, y1), ink(kit::kCream), title);
      kit::Wrapped(d, f.ui, st(18), ImVec2(x + st(1), y2 + st(1)), ink(IM_COL32(0, 0, 0, 170)), text, room);
      kit::Wrapped(d, f.ui, st(18), ImVec2(x, y2), ink(IM_COL32(241, 234, 211, 235)), text, room);
      if (s.where) CardWhere(d, st, ImVec2(x, y3), s, words);
      // How many cards there are, which this is, and which were seen already.
      const float dash = st(11), gap = st(4), x0 = st.P(1232, 0).x - float(kSlideCount) * dash - float(kSlideCount - 1) * gap, y = st.P(0, 630).y;
      for (int i = 0; i < kSlideCount; ++i) {
        const ImVec2 a(x0 + float(i) * (dash + gap), y);
        d->AddRectFilled(a, ImVec2(a.x + dash, a.y + st(2)), IM_COL32(241, 234, 211, i == load_now_.slide ? 245 : card_seen_[size_t(i)] ? 115 : 50));
      }
      }
    }
    // ---- how far it is
    const float beach = loading_ == Loading::kGoes ? 1.0f : SceneComes() ? bf::reborn::menu_scene::progress() : 1 - float(std::exp(-(now - load_since_) / 4));
    load_beach_ = beach;
    const float want = load_want_ >= 0 ? std::exchange(load_want_, -1.0f) : load_base_ + (1 - load_base_) * beach;
    load_bar_ += (std::max(want, load_bar_) - load_bar_) * std::min(1.0f, io.DeltaTime * 6);
    if (load_panel_ || prep_steps_) return FadeFrom(d, first, over);  // (a box has its own bar, a first start its steps)
    const ImVec2 b0(st.P(48, 658)), b1(st.P(1232, 661));
    d->AddRectFilled(b0, b1, IM_COL32(241, 234, 211, 52), st(1.5f));
    if (load_bar_ > 0.004f) d->AddRectFilled(b0, ImVec2(b0.x + (b1.x - b0.x) * load_bar_, b1.y), kit::kGold, st(1.5f));
    kit::Spaced(d, f.typed, st(13), ImVec2(b0.x, st.P(0, 673).y), IM_COL32(241, 234, 211, 220), status, st(0.4f));
    FadeFrom(d, first, over);
  }
