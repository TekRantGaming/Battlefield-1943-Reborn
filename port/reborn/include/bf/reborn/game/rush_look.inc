// What is seen of a station in a player's game by the clock of its sounds (game/rush_sound.inc, which brings this in): the lamps
// of an armed one flash once with each call of its horn, the one at the tip of its antenna flickers while the clock rings, and
// where one blew up it burns and smokes. All of them are effects of ours in the level (rush_station_level.cpp), started and ended by
// their names through the game's own effect manager.
#include <bf/reborn/rush_station.h>

namespace bf1943::sv { void NoteAlarm(const float at[3]); }  // sound_visualiser.cpp: for players who hear badly

namespace bf::reborn::rush {
namespace {
struct Look {
  uint32_t flash[2] = {}, flicker[2] = {};  // the game's numbers
  bool rings[2] = {};
  struct Fire {
    uint32_t number = 0;
    int how = 0;  // 0 none, 1 thin smoke, 2 it burns
    double tried = -9, blown = -99;
  };
  std::array<std::array<Fire, 2>, 8> fires;
} look;

// As the station stands in the level, turned and as its ground lies. Turned and upright, if this game has never seen it armed.
Stand StandOf(const Spot& at) {
  Stand stand;
  if (station::stands(at, stand)) return stand;
  const float turn = at.heading * 3.14159265f / 180, c = std::cos(turn), s = std::sin(turn);
  return {c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, at.x, at.y, at.z, 0};
}
void Flash(PPCContext& ctx, uint8_t* base, int k, const Spot& at, sound::Id horn, double metres) {
  if (horn == sound::kSounds) return;
  Stop(ctx, base, look.flash[k]);
  look.flash[k] = Start(ctx, base, station::seen_from(station::kFlash + std::to_string(int(horn) + 1), metres), StandOf(at));
  const float place[3] = {at.x, at.y + kUp, at.z};
  bf1943::sv::NoteAlarm(place);
}
// Eight times a second is too much for some eyes: who has set fewer flashes sees the horn's alone.
void Flicker(PPCContext& ctx, uint8_t* base, int k, const Spot& at, double metres) {
  if (look.rings[k]) return;
  look.rings[k] = true;
  if (rex::cvar::GetFlagByName("native_x_renderer_reduce_flashes") == "off") look.flicker[k] = Start(ctx, base, station::seen_from(station::kFlicker, metres), StandOf(at));
}
void Dark(PPCContext& ctx, uint8_t* base, int k) {
  Stop(ctx, base, look.flash[k]), Stop(ctx, base, look.flicker[k]);
  look.flash[k] = look.flicker[k] = 0, look.rings[k] = false;
}
void Blown(int b, int k, double now) {
  if (size_t(b) < look.fires.size()) look.fires[size_t(b)][size_t(k)].blown = now;
}
// The place of a blast burns as a shot tank does while its base is fought for, and for 45 seconds at least. Then it smokes thinly
// until the round ends. The game leaves out what is far away, so what does not run is tried again. Without a view all goes out.
void Burn(PPCContext& ctx, uint8_t* base, const View* v, double now) {
  for (size_t b = 0; b < look.fires.size(); ++b)
    for (size_t k = 0; k < 2; ++k) {
      Look::Fire& fire = look.fires[b][k];
      int how = 0;
      if (v && b < v->plan->bases.size()) {
        const bool fallen = int(b) < v->state.base, fought = int(b) == v->state.base && v->state.station[k].is == Is::kBlown;
        how = fought || (fallen && now - fire.blown < 45) ? 2 : fallen ? 1 : 0;
      }
      if (how == fire.how && (how == 0 || now - fire.tried < 2 || Plays(ctx, base, fire.number))) continue;
      Stop(ctx, base, fire.number);
      fire.how = how, fire.tried = now;
      fire.number = how ? Start(ctx, base, how == 2 ? station::kBurning : station::kSmoking, Upright(v->plan->bases[b].station[k], 0)) : 0;
    }
}
}  // namespace
}  // namespace bf::reborn::rush
