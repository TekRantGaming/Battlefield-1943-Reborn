// Rush: who plays on which side in the next round (docs/r2d/rush.md, "The sides"). A part of rush_server.inc.
//
// The game itself puts everybody on the other side whenever a level loads (its pick, sub_8239A210), but not reliably: with more
// than two players of difference it leaves people without a squad where they are. Here each player's next side is noted while the
// round before still stands: who attacked defends, and the other way round, whatever nation attacks on the next map. Everybody is
// moved in the tick that takes the old level down, so all counts are right from the new one's first moment, and the game's pick is
// answered from the note, however long a player's own loading takes. Their squads come along (squads.cpp, SidesSwapped).
// Bots stay on their side, as their names and kits belong to it. bots.cpp evens the sides by number as the next round begins.
REX_EXTERN(__imp__sub_8239A210);  // (player, the level's AutoTeam data): the game's pick of a team as a level loads
REX_EXTERN(sub_82374F90);         // (player, team): the team itself, for the network
REX_EXTERN(sub_82399AE8);         // (player, team, find a squad, keep to the most a team may have): seats a player
namespace bf1943::squads { void SidesSwapped(PPCContext& ctx, uint8_t* base); }

namespace bf::reborn::rush {
namespace {
struct Seat {
  uint32_t player = 0;
  std::string name;
  int was = 0, next = 0;
  bool picked = false;
};
struct Sides {
  std::vector<Seat> seats;
  const Map* map = nullptr;  // the round that is on, or the last one of the rotation
  bool began = false;        // the server's first round was said
  bool noted = false;        // the rotation has said what comes for the level change under way
  bool moved = true;
  double at = -1000;
  bool checked = true;
} sides;

template <typename Fn>
void EachPlayer(const uint8_t* base, Fn&& fn) {
  if (!base || !(ctf::Load32(base, 0x82AF574C) & 1)) return;
  const uint32_t manager = ctf::Load32(base, ctf::kGameContext + 40);
  if (!ctf::Readable(manager, 128)) return;
  const uint32_t begin = ctf::Load32(base, manager + 84), end = ctf::Load32(base, manager + 88);
  if (begin >= end || end - begin > uint32_t(bf1943::kPlayerListLimit) * 4 || !ctf::Readable(begin, end - begin)) return;
  for (uint32_t at = begin; at < end; at += 4)
    if (const uint32_t p = ctf::Load32(base, at); ctf::Readable(p, 0x260)) fn(p);
}

void Note(const uint8_t* base, const Map* old_map, const Map* next_map) {
  sides.seats.clear();
  if (!old_map || !next_map) return;  // before and after another mode the game decides
  EachPlayer(base, [&](uint32_t p) {
    const int team = int(ctf::Load32(base, p + 48));
    if (bf1943::IsBotPlayer(p) || (team != 1 && team != 2)) return;
    Seat s;
    s.player = p, s.name = ctf::GuestText(base, ctf::Load32(base, p + 0x18), ctf::Load32(base, p + 0x1C)), s.was = team;
    s.next = old_map == next_map && !sides.noted ? team : team == old_map->attackers ? 3 - next_map->attackers : next_map->attackers;
    sides.seats.push_back(s);
  });
  sides.at = Now(), sides.checked = sides.moved = sides.seats.empty();
}
// Their note, if it is still them: who joins later can get the object of somebody who left.
Seat* SeatOf(const uint8_t* base, uint32_t player) {
  for (Seat& s : sides.seats)
    if (s.player == player) return ctf::GuestText(base, ctf::Load32(base, player + 0x18), ctf::Load32(base, player + 0x1C)) == s.name ? &s : nullptr;
  return nullptr;
}
}  // namespace

void round_change(const Map* map, bool second) {
  sides.noted = std::exchange(sides.began, true);
  Note(s.base, sides.map, map);
  for (const Seat& seat : sides.seats)
    REXLOG_INFO("BF rush: {} was on the side of {} and starts the next round on the side of {}", seat.name, ctf::TeamName(seat.was), ctf::TeamName(seat.next));
  sides.map = map;
  s.second = second, s.changed_at = Now();
  // The players' games hear of the mode before they load the level.
  std::string body(1, char(kOtherMode));
  if (map) {
    State t;
    t.on = true, t.second = second, t.attackers = map->attackers, t.tickets = t.full = tickets_setting(), t.round = uint8_t(s.rounds + 1);
    if (const Plan* plan = plan_of(map->folder)) t.bases = int(plan->bases.size());
    body = pack(t);
  }
  {
    std::lock_guard lock(s.mutex);
    if (!map && s.body.empty()) return;  // no round of this mode so far: the host has nothing to say
    s.body = body, ++s.version;
  }
  const std::filesystem::path dir = ctf::EventDir();
  if (!dir.empty() && REXCVAR_GET(bf_gm_backend).empty()) bf::reborn::tick_files::write_bytes(dir / "rush_state.bin", body);
}

void level_change() {
  // The game loads its own level anew: the same round once more, everybody as they are.
  if (!sides.noted) Note(s.base, sides.map, sides.map);
  sides.noted = false;
  s.points.clear();
  station::level_change();
  s.running = false, s.round_seen = 0, s.plan = nullptr, s.changed_at = Now();
}

int next_side(const uint8_t* base, uint32_t player) {
  const Seat* seat = SeatOf(base, player);
  return seat ? seat->next : 0;
}

void sides_tick(PPCContext& ctx, uint8_t* base, uint32_t server_object) {
  if (sides.checked) return;
  if (!sides.moved) {
    // The old level is gone as soon as the server has none (+104): nobody has a soldier any more, and the players' games show nothing
    // of it whose names could turn round.
    if (!ctf::Readable(server_object, 108) || ctf::Load32(base, server_object + 104) != 0) return;
    sides.moved = true, sides.at = Now();
    bool swapped = false;
    EachPlayer(base, [&](uint32_t p) {
      const Seat* seat = SeatOf(base, p);
      if (!seat) return;
      swapped |= seat->next != seat->was;
      PPCContext call = ctx;
      call.r3.u64 = p, call.r4.u64 = uint64_t(seat->next);
      sub_82374F90(call, base);
    });
    if (swapped) bf1943::squads::SidesSwapped(ctx, base);
    return;
  }
  if (Now() - sides.at < 25) return;
  sides.checked = true;
  EachPlayer(base, [&](uint32_t p) {
    if (const Seat* seat = SeatOf(base, p)) {
      const int team = int(ctf::Load32(base, p + 48));
      REXLOG_INFO("BF rush: {} is on the side of {} now, {}{}", seat->name, ctf::TeamName(team), team == seat->next ? "as noted" : "NOT as noted",
                  seat->picked ? "" : " (the game has not asked for it yet)");
    }
  });
}
}  // namespace bf::reborn::rush

REX_HOOK_RAW(sub_8239A210) {
  namespace rush = bf::reborn::rush;
  namespace ctf = bf1943::ctf;
  const uint32_t player = ctx.r3.u32;
  rush::Seat* seat = REXCVAR_GET(server) && ctf::Readable(player, 0x140) ? rush::SeatOf(base, player) : nullptr;
  if (!seat) return __imp__sub_8239A210(ctx, base);
  seat->picked = true;
  PPCContext call = ctx;
  call.r3.u64 = player, call.r4.u64 = 0;  // over nobody's side, so that it is a real change for the player's game as well
  sub_82374F90(call, base);
  call = ctx;
  call.r3.u64 = player, call.r4.u64 = uint64_t(seat->next), call.r5.u64 = 1, call.r6.u64 = 0;
  sub_82399AE8(call, base);
  if (ctf::Load32(base, player + 80) != 0) ctf::Store32(base, player + 80, uint32_t(3 - seat->next));  // (the wanted team, as the game leaves it)
}
