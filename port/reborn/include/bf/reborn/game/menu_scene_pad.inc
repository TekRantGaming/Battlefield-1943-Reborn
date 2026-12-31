// The main menu's scene, in the program that draws it: its camera, and no hand on its controls (docs/r2d/main-menu.md).
// A part of Reborn's benchmark.cpp, in its nameless namespace, whose way with the game's free view it takes over.
struct SceneCamera {
  uint32_t soldier = 0;
  Clock::time_point began{};  // the first time that the camera was put there
  bool there = false, told = false;
  float handed = 1;
} g_scene_camera;

void ScenePad(PPCContext& ctx, uint8_t* base, uint8_t* pad) {
  namespace menu_scene = bf::reborn::menu_scene;
  std::memset(pad, 0, 12);
  {  // no idle kick: the look stick goes right and left now and then, as for the benchmark (Pad)
    static uint32_t reads = 0;
    const uint32_t at = reads++ % 600;
    if (at < 8) {
      const uint16_t v = uint16_t(int16_t(at < 4 ? 24576 : -24576));
      pad[8] = uint8_t(v >> 8), pad[9] = uint8_t(v & 0xFF);
    }
  }
  SceneCamera& me = g_scene_camera;
  const uint32_t client = freecam::Client(), soldier = SoldierNow(base);
  const uint32_t camera = client ? camera_path::Load32(base, client + 0xA4) : 0;
  if (!camera || !soldier) return;
  if (!me.there) {  // the matrices' handedness from the player's view
    float pos[3], right[3], back[3];
    if (!comms::Camera(pos, right, back)) return;
    const V3 b{back[0], back[1], back[2]}, r{right[0], right[1], right[2]};
    me.handed = camera_path::Dot(camera_path::Cross(V3{0, 1, 0}, b), r) >= 0 ? 1.f : -1.f;
    me.there = true, me.began = Clock::now();
    rex::cvar::SetFlagByName("native_x_renderer_hide_hud", "true");
    REXLOG_INFO("BF menu scene: the camera stands");
    menu_scene::board();
  }
  if (soldier != me.soldier) {  // his spawn takes the view
    me.soldier = soldier;
    PPCContext call = ctx;
    call.r3.u64 = client;
    call.r4.u64 = 1;  // the free view (free_cam.cpp kFreeView)
    sub_82254B28(call, base);
  }
  // A hand holds the camera: slow, and never the same way twice in a row.
  const float t = float(std::chrono::duration<double>(Clock::now() - me.began).count());
  V3 eye{menu_scene::kCamera[0], menu_scene::kCamera[1], menu_scene::kCamera[2]};
  V3 look{menu_scene::kLooksAt[0], menu_scene::kLooksAt[1], menu_scene::kLooksAt[2]};
#if defined(BF_DEV_TOOLS)
  // BF_MENU_SCENE_VIEW="x,y,z;x,y,z" (tests): another eye and another middle.
  static const std::string other = [] { const char* v = std::getenv("BF_MENU_SCENE_VIEW"); return std::string(v ? v : ""); }();
  if (!other.empty()) std::sscanf(other.c_str(), "%f,%f,%f;%f,%f,%f", &eye.x, &eye.y, &eye.z, &look.x, &look.y, &look.z);
#endif
  const V3 ahead = camera_path::Norm(V3{look.x - eye.x, 0, look.z - eye.z}), aside{-ahead.z, 0, ahead.x};
  const float side = 0.20f * std::sin(t * 0.157f) + 0.06f * std::sin(t * 0.41f + 1.3f);
  eye = eye + aside * side + V3{0, 0.07f * std::sin(t * 0.21f + 0.6f), 0} + ahead * (0.12f * std::sin(t * 0.113f));
  look = look + aside * (0.9f * std::sin(t * 0.093f + 2.0f)) + V3{0, 0.45f * std::sin(t * 0.127f), 0};
  camera_path::WriteCamera(base, camera, eye, look, me.handed);
  // The sea and the planes, softly in and out.
  static float loud = 0;
  static Clock::time_point heard = Clock::now();
  const auto now = Clock::now();
  const float most = me.told ? menu_scene::sound() : 0, step = 25.0f * float(std::chrono::duration<double>(now - heard).count());
  heard = now;
  if (loud != most) {
    loud = loud < most ? std::min(most, loud + step) : std::max(most, loud - 3 * step);
    rex::cvar::SetFlagByName("bf_master_volume", std::to_string(loud));
  }
  static bool rested = false;
  if (const bool rests = me.told && menu_scene::resting(); rests != rested)
    rested = rests, rex::cvar::SetFlagByName("bf_max_fps", rests ? "30" : "60");
  // The level's last pieces and the sky settle first, and a plane is in the air.
#if defined(BF_DEV_TOOLS)
  static const float settles = [] { const char* v = std::getenv("BF_MENU_SCENE_SETTLES"); return v ? float(std::atof(v)) : 1.5f; }();
#else
  constexpr float settles = 1.5f;
#endif
  // The soldier too: he drops the last two metres to the sand. (Never longer than 12 seconds for him.)
  static bool stands = false;
  static float looked = 0;
  if (!me.told && !stands && t - looked > 0.1f) {
    looked = t;
    std::error_code none;
    stands = std::filesystem::exists(menu_scene::stands_file(false), none);
  }
  if (!me.told && t > settles && (stands || t > 12)) {
    me.told = true;
    menu_scene::tell_ready();
  }
}
