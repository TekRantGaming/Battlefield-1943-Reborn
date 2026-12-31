// The bots on the carriers of Coral Sea (docs/r2d/bots.md). A part of Reborn's bots.cpp, in its nameless namespace, before its
// tick.
//
// Each side has two carriers next to each other there. Who found no plane on its own deck picked one on the neighbour's, 90 m off,
// or went after its squad to it, and walked into the sea: 30 of 40 deaths in four minutes with 32 bots.
namespace fresh {

// Is there a deck under this place, up to 3 m below the feet of who stands on `y`?
bool DeckUnder(PPCContext& ctx, uint8_t* base, uint32_t soldier, float x, float y, float z) {
  const float from[3] = {x, y + 0.9f, z}, to[3] = {x, y - 3.0f, z};
  float f = 1.0f, hit[3] = {};
  bool failed = false;
  const bool met = Ray(ctx, base, soldier, from, to, &f, hit, &failed);
  return failed || (met && f < 0.999f);
}

// The whole way over to `to` has a deck under it: it is on the same ship. (A tower in between may swallow a ray or two.)
bool SameDeck(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float me[3], const float to[3]) {
  if (!On(kFly)) return true;
  const float d = Dist2D(me, to);
  const int n = std::max(1, int(d / 5.0f));
  int gone = 0;
  for (int k = 1; k < n; ++k) {
    const float s = float(k) / float(n);
    if (!DeckUnder(ctx, base, soldier, me[0] + (to[0] - me[0]) * s, me[1], me[2] + (to[2] - me[2]) * s) && ++gone > 2) return false;
  }
  return true;
}

// Every tick, after its way is steered: it waits on the deck while no plane is free, and does not step over the edge.
void OnDeck(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const float pos[3], Clock::time_point now) {
  if (!On(kFly) || now < bot.chute_until || !DeckUnder(ctx, base, soldier, pos[0], pos[1], pos[2])) return;
  if (!bot.mount) {
    bot.forward = bot.strafe = 0, bot.sprint = false;
    bot.pin_since = {};  // (it stands because it waits)
    return;
  }
  const float go = std::hypot(bot.forward, bot.strafe);
  if (go < 0.05f) return;
  // Its walk in the world: forward along its yaw, strafe across it (as Steer divides it).
  const float way = bot.yaw + std::atan2(bot.strafe, bot.forward), reach = bot.sprint ? 2.6f : 1.8f;
  for (float turn : {0.0f, 0.6f, -0.6f, 1.2f, -1.2f, 1.9f, -1.9f}) {
    const float w = way + turn;
    if (!DeckUnder(ctx, base, soldier, pos[0] - std::sin(w) * reach, pos[1], pos[2] + std::cos(w) * reach)) continue;
    if (turn != 0.0f) {
      const float rel = WrapAngle(w - bot.yaw);
      bot.forward = go * std::cos(rel), bot.strafe = go * std::sin(rel), bot.sprint = false;
    }
    return;
  }
  bot.forward = bot.strafe = 0, bot.sprint = false;
}

}  // namespace fresh
