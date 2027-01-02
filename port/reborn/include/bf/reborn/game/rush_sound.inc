// What a station sounds like in a player's game (bf/reborn/rush_sound.h, docs/r2d/rush.md), and by the same clock what is seen of
// it there (game/rush_look.inc). A part of rush_server.inc, in Reborn's ctf.cpp.
//
// The game plays all of it: its effect manager gets a template of ours and the station's place, so direction, distance, walls,
// the dull ears after a near blast and the volume settings are its own. That manager has no lock, so everything here runs in the
// client's tick (vehicle_camera.cpp). It goes by what the server said last: who joins late hears a running alarm at once, and
// nothing goes on that the server no longer says.
//
// In a split screen every player has a game of their own, and all of them come out of the same speakers. So each station sounds in
// one of them only, the one whose player is nearest to it (split_screen.h). The others count its turns along, for their lamps.
#include <bf/reborn/rush_sound.h>
#include <bf/reborn/split_screen.h>

REX_EXTERN(sub_82252C38);  // (): the root of a player's game
REX_EXTERN(sub_822B9648);  // (effect manager, what, place): starts it and gives its number
REX_EXTERN(sub_822B24A0);  // (effect manager, number): does it still play
REX_EXTERN(sub_822B71A0);  // (effect manager, number): ends it
REX_EXTERN(sub_8264DD88);  // (the files' manager, address of a name, 0): the first thing in the file of that name

namespace bf1943::comms { bool Camera(float pos[3], float right[3], float back[3]); }

namespace bf::reborn::rush {
namespace {
// What the game's functions read from us lies in a small block of its memory.
enum : uint32_t { kPlace = 0, kName = 64, kLetters = 80, kBlock = 256 };
constexpr float kUp = 1;  // a station's middle, above the ground
uint32_t Block(uint8_t* base) {
  static uint32_t block = 0;
  if (!block) {
    block = REX_KERNEL_MEMORY()->SystemHeapAlloc(kBlock, 16);
    if (block) std::memset(base + block, 0, kBlock);
  }
  return block;
}
// How something stands: a matrix, its place in the last row.
using Stand = std::array<float, 16>;
Stand Upright(const Spot& at, float up) { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, at.x, at.y + up, at.z, 0}; }
uint32_t FileOf(PPCContext& ctx, uint8_t* base, const std::string& name) {
  const uint32_t files = ctf::Load32(base, 0x82CADB80), block = Block(base);
  if (!files || !block || name.size() > 100) return 0;
  std::memcpy(base + block + kLetters, name.c_str(), name.size() + 1);
  ctf::Store32(base, block + kName, block + kLetters);
  PPCContext call = ctx;
  call.r3.u64 = files, call.r4.u64 = block + kName, call.r5.u64 = 0;
  sub_8264DD88(call, base);
  return call.r3.u32;
}

struct Voice {
  sound::Id id = sound::kSounds;
  uint32_t number = 0;  // the game's, 0: silent
  double since = 0;
  bool waits = false;  // a horn, for the silence of the other station's
  bool mute = false;   // it sounds in another player's game
  int turn = -1;       // the last one that had its flash
  // Which turn of an alarm runs now, -1: none.
  int turn_at(double now) const { return id == sound::kSounds || waits ? -1 : int((now - since) / sound::seconds_of(id)); }
};
struct Ears {
  uint32_t manager = 0, highest = 0;
  Voice alarm[2], bell[2], hand[2];
  double lever[2] = {-9, -9};  // when each was armed: the alarm begins behind the sound of its lever
  uint32_t here = ~0U;         // a bit for each station that this game sounds
  sound::News news;
} ears;

// Starts what the game knows by this name, where and as it says.
uint32_t Start(PPCContext& ctx, uint8_t* base, const std::string& name, const Stand& stand) {
  const uint32_t what = FileOf(ctx, base, name), block = Block(base);
  if (!what || !block) {
    static std::vector<std::string> said;
    if (std::find(said.begin(), said.end(), name) == said.end()) {
      said.push_back(name);
      REXLOG_WARN("BF rush: the game has no {}", name);
    }
    return 0;
  }
  for (uint32_t i = 0; i < stand.size(); ++i) ctf::Store32(base, block + kPlace + 4 * i, std::bit_cast<uint32_t>(stand[i]));
  PPCContext call = ctx;
  call.r3.u64 = ears.manager, call.r4.u64 = what, call.r5.u64 = block + kPlace;
  sub_822B9648(call, base);
  ears.highest = std::max(ears.highest, call.r3.u32);
  return call.r3.u32;
}
bool Plays(PPCContext& ctx, uint8_t* base, uint32_t number) {
  if (!number) return false;
  PPCContext call = ctx;
  call.r3.u64 = ears.manager, call.r4.u64 = number;
  sub_822B24A0(call, base);
  return (call.r3.u32 & 0xFF) != 0;
}
void Stop(PPCContext& ctx, uint8_t* base, uint32_t number) {
  if (!Plays(ctx, base, number)) return;
  PPCContext call = ctx;
  call.r3.u64 = ears.manager, call.r4.u64 = number;
  sub_822B71A0(call, base);
}
// Brings a voice to what is wanted: at once from silence and into it, else when the turn that runs falls silent. `other`: the
// other station's horn. This one begins when that one has just called.
void Follow(PPCContext& ctx, uint8_t* base, Voice& v, sound::Id want, int station, const Spot& at, double now, const Voice* other = nullptr) {
  const bool mute = !(ears.here >> station & 1), silence = want == sound::kSounds, same = v.id == want && (silence || v.mute == mute);
  const bool plays = v.mute ? v.id != sound::kSounds && !v.waits : Plays(ctx, base, v.number);
  if (same && !v.waits && (plays || silence || !sound::kKinds[want].loop || now - v.since < 0.5)) return;
  if (plays && !same && !silence && !sound::between_turns(v.id, now - v.since)) return;
  Stop(ctx, base, v.number);
  v = {want, 0, now};
  if (silence) return;
  v.mute = mute, v.waits = other && other->id != sound::kSounds && !other->waits && !sound::may_begin(want, other->id, now - other->since);
  if (!v.waits && !mute) v.number = Start(ctx, base, sound::template_name(want, station), Upright(at, kUp));
}
}  // namespace
}  // namespace bf::reborn::rush
#include <bf/reborn/game/rush_look.inc>
namespace bf::reborn::rush {
namespace {
#if defined(BF_DEV_TOOLS)
// BF_DEV_RUSH_SOUNDS=<seconds>:<name>,<name>..: while no alarm runs, one sound after the other, the game's as well as ours, high in
// the air over station B of the first base. There is nothing around it, so all are measured alike.
void Compare(PPCContext& ctx, uint8_t* base, const View& v, double now) {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> out;
    const char* list = std::getenv("BF_DEV_RUSH_SOUNDS");
    for (std::string left = list ? list : ""; !left.empty();) {
      const size_t end = std::min(left.find_first_of(":,"), left.size());
      out.push_back(left.substr(0, end)), left.erase(0, end + 1);
    }
    return out;
  }();
  static uint32_t number = 0;
  static double since = 0;
  static size_t next = 1;
  if (names.size() < 2 || now - since < std::atof(names[0].c_str())) return;
  Stop(ctx, base, number);
  number = 0, since = now;
  if (v.state.station[0].is == Is::kArmed || v.state.station[1].is == Is::kArmed) return;
  number = Start(ctx, base, names[next], Upright(v.plan->bases[0].station[1], 300));
  REXLOG_INFO("BF rush: beside ours: {}{}", names[next], number ? "" : " (the game does not have it)");
  next = next + 1 < names.size() ? next + 1 : 1;
}
#endif
}  // namespace

void sounds_tick(PPCContext& ctx, uint8_t* base) {
  if (REXCVAR_GET(server) || (!on() && !ears.manager)) return;
  PPCContext call = ctx;
  sub_82252C38(call, base);
  const uint32_t game = ctf::Readable(call.r3.u32, 56) ? ctf::Load32(base, call.r3.u32 + 52) : 0;
  const uint32_t manager = ctf::Readable(game, 112) ? ctf::Load32(base, game + 108) : 0;
  // In another level the numbers of the one before mean nothing, or something else.
  if (manager != ears.manager || !ctf::Readable(manager, 144) || ctf::Load32(base, manager + 136) < ears.highest) ears = {}, look = {};
  if (!ctf::Readable(manager, 144)) return;
  const View v = view();
  const double now = Now();
  if (!v.fresh()) {
    if (ears.manager) {
      for (int k = 0; k < 2; ++k)
        for (Voice* voice : {&ears.alarm[k], &ears.bell[k], &ears.hand[k]}) Follow(ctx, base, *voice, sound::kSounds, k, {}, now);
      Dark(ctx, base, 0), Dark(ctx, base, 1), Burn(ctx, base, nullptr, now);
      split_screen::sounds_here(nullptr, {});
    }
    ears = {}, look = {};
    return;
  }
  ears.manager = manager;
  const int bases = int(v.plan->bases.size());
  float camera[3], right[3], back[3];
  const bool looks = bf1943::comms::Camera(camera, right, back);
  const auto metres_to = [&](const Spot& at) { return looks ? std::hypot(camera[0] - at.x, camera[1] - at.y, camera[2] - at.z) : 0; };
  for (const Event& e : ears.news.next(v.state)) {
    if (e.station < 0 || e.station > 1 || e.base < 0 || e.base >= bases) continue;
    const Spot& at = v.plan->bases[size_t(e.base)].station[size_t(e.station)];
    const sound::Id id = e.what == What::kArmed ? sound::kArmed : e.what == What::kDisarmed ? sound::kDisarmed : e.what == What::kBlown ? sound::kBlast : sound::kSounds;
    if (e.what == What::kArmed) ears.lever[e.station] = now;
    if (e.what == What::kBlown) Blown(e.base, e.station, now);
    if (id == sound::kSounds || !(ears.here >> e.station & 1)) continue;
    for (int left = id == sound::kBlast ? sound::blows(metres_to(at)) : 1; left > 0; --left) Start(ctx, base, sound::template_name(id, 0), Upright(at, kUp));
  }
  Burn(ctx, base, &v, now);
  const bool over = v.state.base >= bases;  // all have fallen
  const auto& spots = v.plan->bases[size_t(std::min(v.state.base, bases - 1))].station;
  const float places[2][2] = {{spots[0].x, spots[0].z}, {spots[1].x, spots[1].z}};
  ears.here = split_screen::sounds_here(looks ? camera : nullptr, places);
  for (int k = 0; k < 2; ++k) {
    const Spot& at = spots[size_t(k)];
    Voice& horn = ears.alarm[k];
    const double metres = metres_to(at);
    const sound::Heard want = over ? sound::Heard{} : sound::heard_at(v.state, k, horn.id);
    Follow(ctx, base, horn, now - ears.lever[k] < 0.35 ? sound::kSounds : want.alarm, k, at, now, &ears.alarm[1 - k]);
    Follow(ctx, base, ears.bell[k], want.bell, k, at, now);
    Follow(ctx, base, ears.hand[k], want.hand, k, at, now);
    if (want.alarm == sound::kSounds) Dark(ctx, base, k);
    else if (const int turn = horn.turn_at(now); turn != horn.turn) horn.turn = turn, Flash(ctx, base, k, at, horn.id, metres);
    if (want.bell != sound::kSounds) Flicker(ctx, base, k, at, metres);
  }
#if defined(BF_DEV_TOOLS)
  Compare(ctx, base, v, now);
#endif
}
}  // namespace bf::reborn::rush
