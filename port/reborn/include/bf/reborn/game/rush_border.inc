// The border of Rush on the game's own maps, the small one and the deploy screen's. A part of rush_server.inc, in Reborn's ctf.cpp;
// here everything runs in a player's game, on the game's own thread.
//
// The game shades by itself what lies outside of a combat area's ring. A level has one ring, for both sides and for the whole
// round. In Rush each side has its own ground, and it changes with each base: so the maps are given that ground here, and the
// next one as soon as it changes, and the game lets the old one fade out and the new one fade in. Who is really out of bounds is
// said by the server (rush_server.inc). The areas of a map's picture are known by their names, and one that is known keeps its
// corners: so each ground has a name of its own.
REX_EXTERN(sub_8240F790);
namespace bf1943 { bool LevelLoaded(); }  // auto_join.cpp
namespace bf::reborn::rush {
const Ring* own_ground(const View& v, int team) {
  if (!v.fresh() || (team != 1 && team != 2)) return nullptr;
  const bool attacks = team == v.state.attackers;
  const int base = v.state.base - (attacks && v.state.opens > 0 && v.state.base > 0 ? 1 : 0);
  if (base < 0 || base >= int(v.plan->bases.size())) return nullptr;
  const Ring& ring = attacks ? v.plan->bases[size_t(base)].attack_zone : v.plan->bases[size_t(base)].defend_zone;
  return ring.size() < 3 ? nullptr : &ring;
}
namespace {
struct {
  uint32_t block = 0;     // our piece of the game's memory: what the game calls an area's info, its name and its corners
  std::string shown;      // the ground that the picture has now, by its name
  std::string level_own;  // the level's own area, as long as the picture has it
  uint32_t areas = 0;     // how many areas the picture had after our last look: with fewer it is a new one, of the next level
  bool ours = false;      // the call that runs is ours
  bool level_in = false;  // the level was in at our last look
} on_maps;
constexpr uint32_t kInfo = 176, kNameRoom = 80, kCorners = 128;

void set_float(uint8_t* base, uint32_t at, float f) {
  uint32_t bits;
  std::memcpy(&bits, &f, 4);
  bf1943::ctf::Store32(base, at, bits);
}
void switch_area(PPCContext& ctx, uint8_t* base, uint32_t picture, const std::string& name, const Ring* on) {
  namespace ctf = bf1943::ctf;
  if (!on_maps.block) on_maps.block = REX_KERNEL_MEMORY()->SystemHeapAlloc(kInfo + kNameRoom + kCorners * 16, 16);
  if (!on_maps.block || name.size() + 1 > kNameRoom || (on && on->size() > kCorners)) return;
  const uint32_t info = on_maps.block, text = info + kInfo, corners = text + kNameRoom;
  std::memset(base + info, 0, kInfo + kNameRoom);
  base[info] = on ? 1 : 0;
  std::memcpy(base + text, name.data(), name.size());
  ctf::Store32(base, info + 4, text), ctf::Store32(base, info + 8, text + uint32_t(name.size())), ctf::Store32(base, info + 12, text + uint32_t(name.size()) + 1);
  uint32_t end = corners;
  if (on)
    for (const auto& c : *on) {
      set_float(base, end, c.x), set_float(base, end + 4, 0), set_float(base, end + 8, c.z), set_float(base, end + 12, 0);
      end += 16;
    }
  ctf::Store32(base, info + 160, corners), ctf::Store32(base, info + 164, end), ctf::Store32(base, info + 168, end);
  PPCContext call = ctx;
  call.r1.u64 = (ctx.r1.u32 - 0x200) & ~0xFu;
  call.r3.u64 = picture, call.r4.u64 = info;
  on_maps.ours = true;
  sub_8240F790(call, base);
  on_maps.ours = false;
}
}  // namespace

void border_on_maps(PPCContext& ctx, uint8_t* base, uint32_t hud) {
  namespace ctf = bf1943::ctf;
  const uint32_t picture = hud + 0x24F20;
  // Between two levels, and until the next one is in: what we did was done to the old level's picture.
  if (!bf1943::LevelLoaded()) {
    if (std::exchange(on_maps.level_in, false)) on_maps.shown.clear(), on_maps.level_own.clear(), on_maps.areas = 0;
    return;
  }
  on_maps.level_in = true;
  if (!ctf::Readable(picture, 0x40) || !ctf::Load32(base, picture + 32)) return;  // it is not made yet
  if (const uint32_t areas = ctf::Load32(base, picture + 56); !areas || areas < on_maps.areas) {
    on_maps.shown.clear(), on_maps.areas = 0;
    if (!areas) on_maps.level_own.clear();
  }
  const View v = view();
  const int team = bf1943::comms::Team();
  const Ring* ring = own_ground(v, team);
  if (!ring) return;
  const bool attacks = team == v.state.attackers;
  const std::string want = std::format("rush {} {} {}", v.state.second ? 2 : 1, attacks ? "attack" : "defend", v.state.base - (attacks && v.state.opens > 0 ? 1 : 0));
  if (want == on_maps.shown && on_maps.level_own.empty()) return;
  if (want != on_maps.shown) {
    if (!on_maps.shown.empty()) switch_area(ctx, base, picture, on_maps.shown, nullptr);
    switch_area(ctx, base, picture, want, ring);
    on_maps.shown = want;
  }
  if (!on_maps.level_own.empty()) {
    switch_area(ctx, base, picture, on_maps.level_own, nullptr);
    on_maps.level_own.clear();
  }
  on_maps.areas = ctf::Load32(base, picture + 56);
  REXLOG_INFO("BF rush: the maps show {} ({} areas in their picture)", want, on_maps.areas);
}
}  // namespace bf::reborn::rush

// A map's picture gets an area, or one is switched on or off. The level's own ring stays only until the side's ground is known.
REX_EXTERN(__imp__sub_8240F790);
REX_HOOK_RAW(sub_8240F790) {
  namespace rush = bf::reborn::rush;
  namespace ctf = bf1943::ctf;
  const uint32_t info = ctx.r4.u32;
  if (!rush::on_maps.ours && rush::on() && ctf::Readable(info, 176) && base[info]) {
    const uint32_t a = ctf::Load32(base, info + 4), b = ctf::Load32(base, info + 8);
    if (ctf::Readable(a, 4) && b > a && b - a < rush::kNameRoom) rush::on_maps.level_own.assign(reinterpret_cast<const char*>(base + a), b - a);
  }
  __imp__sub_8240F790(ctx, base);
}
// The HUD's own look for areas that waited for it, each tick.
REX_EXTERN(__imp__sub_8245DEA8);
REX_HOOK_RAW(sub_8245DEA8) {
  const uint32_t hud = ctx.r3.u32;
  __imp__sub_8245DEA8(ctx, base);
  if (bf::reborn::rush::on()) bf::reborn::rush::border_on_maps(ctx, base, hud);
}
