// The bomber's bombs on the pilot's HUD: which are there, and how long until they are back (docs/r2d/large-map.md).
// A part of Reborn's flash_mouse.cpp, in namespace bf1943. Drawn with the pieces and the letters of the game's own HUD
// (xmas_hud.h), left of the vehicle's health in the middle below (right of it
// the game says for some seconds which button does what), on the same stage of 1280 by 720 as the game's.
namespace bombs {

// One bomb, nose down, 8 wide and 20 high.
void Bomb(ImDrawList* d, ImVec2 at, float k, ImU32 body, ImU32 edge) {
  const auto shape = [&](float grow, ImU32 colour) {
    const auto p = [&](float x, float y) { return ImVec2(at.x + (4 + (x - 4) * (1 + grow / 4)) * k, at.y + (10 + (y - 10) * (1 + grow / 10)) * k); };
    const ImVec2 fins[4] = {p(.6f, 0), p(7.4f, 0), p(5.2f, 6), p(2.8f, 6)};
    d->AddConvexPolyFilled(fins, 4, colour);
    const ImVec2 round[10] = {p(2.8f, 4), p(5.2f, 4), p(6.8f, 8), p(7.2f, 11.5f), p(6.6f, 15.5f), p(5, 19), p(3, 19), p(1.4f, 15.5f), p(.8f, 11.5f), p(1.2f, 8)};
    d->AddConvexPolyFilled(round, 10, colour);
  };
  shape(1.1f, edge), shape(0, body);
}

void Draw(ImGuiIO& io, bool deploy, bool menu_open) {
  static double back_at = -10;  // when they came back
  static bool was_empty = false;
  bf::reborn::Bombs b;
  SeatInfo seat;
  if (deploy || menu_open || io.DisplaySize.x < 16 || io.DisplaySize.y < 16 || !comms::InWorld() || !bf::reborn::bombs_of_player(b) || !LocalSeat(seat) ||
      seat.kind != SeatKind::kPlane || rex::cvar::GetFlagByName("native_x_renderer_hide_hud") == "true") {
    was_empty = false;
    return;
  }
  using namespace xmas_hud;
  const double now = ImGui::GetTime();
  const bool empty = b.left > 0;
  if (was_empty && !empty) back_at = now;
  was_empty = empty;
  ImDrawList* d = ImGui::GetForegroundDrawList();
  const Stage st = HudStage(io.DisplaySize);
  const float pair = 21, wide = float(b.all) * pair - 4, x = 648 - wide, y = 621;
  const ImU32 edge = WithAlpha(kShade, 235);
  // In pairs, as they fall: the first pair is the first to go, and the first to come back.
  const float loaded = empty ? (1 - std::clamp(b.left / b.whole, 0.0f, 1.0f)) * float(b.all) : float(b.loaded);
  const bool glow = now - back_at < 1.6 && std::fmod(now - back_at, .4) < .2;
  for (int k = 0; k < b.all; ++k) {
    const bool there = empty ? loaded >= float(k + 1) : k >= b.all - b.loaded;
    for (int side = 0; side < 2; ++side)
      Bomb(d, st.At(x + float(k) * pair + float(side) * 9, y), st.k, there ? (empty ? kGrey : glow ? kGold : kWhite) : IM_COL32(40, 40, 38, 110), there ? edge : WithAlpha(kGrey, 120));
  }
  if (!empty) return;
  Bar(d, st.At(x, y + 27), st.At(x + wide, y + 39), 1 - b.left / b.whole, kWhite);
  const int seconds = int(std::ceil(b.left));
  Right(d, Face::kText, 12 * st.k, st.At(x - 7, 0).x, st.At(0, y + 27).y, kWhite, std::to_string(seconds / 60) + (seconds % 60 < 10 ? ":0" : ":") + std::to_string(seconds % 60));
}

}  // namespace bombs
