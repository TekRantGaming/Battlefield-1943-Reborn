// Explosions and bullet strikes for the ground fog (NativeXRenderer's D267, third step; the user, 30 Nov 2026: "I'd
// like vehicles, bullets and explosions to also be able to interact with it"). Every player's and bot's, not only the
// local player's shots (recoil.cpp): the client's own explosion and bullet entities, which each game runs for what
// happens near it.
//
// Found in the recompiled code (side session, 30 Nov 2026, from the image's type registrations and vtables):
//   - sub_8221C9A8(explosion r3, world matrix r4, normal r5): ClientExplosionEntity's detonation (its main vtable's
//     slot 1). It keeps the blast's place at r3+16 (the matrix's place, 0.2 m along the normal). Its data at *(r3+68):
//     BlastRadius +0x88, ShockwaveRadius +0x94. Called by the ghost projectiles' explode (grenades, rockets, satchels:
//     the networked copies of the server's), by the bullets' hit for explosive shells, and by a vehicle's death.
//   - sub_8222DE28(bullet r3, hit r4, r5): ClientBulletEntity's hit. The hit: its place at r4+0, the surface's normal
//     at r4+16, what was hit at r4+32 (0: nothing, the function returns at once). The bullet's motion at r3+80.
// Each is told to the renderer as it happens (FogBlast, FogShot), from the game's thread; the renderer keeps them for
// the fog's next step.

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <rex/hook.h>
#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>

#include "sound_visualiser.h"

namespace {

uint32_t LoadU32(const uint8_t* base, uint32_t a) {
  return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
}
float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t u = LoadU32(base, a);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
bool Place(const float* p) {
  for (int c = 0; c < 3; ++c)
    if (!std::isfinite(p[c]) || std::abs(p[c]) > 4096.0f) return false;
  return true;
}

std::atomic<uint32_t> g_blasts{0}, g_strikes{0};

}  // namespace

REX_EXTERN(__imp__sub_8221C9A8);
REX_HOOK_RAW(sub_8221C9A8) {
  const uint32_t explosion = ctx.r3.u32;
  const uint32_t from = uint32_t(ctx.lr);
  __imp__sub_8221C9A8(ctx, base);
  if (!explosion) return;
  const float at[3] = {LoadF(base, explosion + 16), LoadF(base, explosion + 20), LoadF(base, explosion + 24)};
  if (!Place(at)) return;
  const uint32_t data = LoadU32(base, explosion + 68);
  float blast = data ? LoadF(base, data + 0x88) : 0.0f, shock = data ? LoadF(base, data + 0x94) : 0.0f;
  if (!std::isfinite(blast)) blast = 0.0f;
  if (!std::isfinite(shock)) shock = 0.0f;
  // The fog blown from its middle out to most of its blast radius (a grenade's few metres, a bomb's ten); the air's
  // speed there the more, the bigger it is.
  const float reach = std::max(blast, shock * 0.5f);
  const float radius = std::clamp(reach * 0.7f, 2.5f, 12.0f);
  const float strength = std::clamp(8.0f + reach, 8.0f, 26.0f);
  native_x_renderer::FogBlast(at, radius, strength);
  bf1943::sv::Note(bf1943::sv::kExplosion, at);  // the sound visualiser (Accessibility)
  const uint32_t n = g_blasts.fetch_add(1, std::memory_order_relaxed);
  if (n < 12 || n % 200 == 0)
    REXLOG_INFO("BF fog: explosion {} at {:.1f} {:.1f} {:.1f} (blast radius {:.1f}, shockwave {:.1f}; called from {:08X})",
                n + 1, at[0], at[1], at[2], blast, shock, from);
}

REX_EXTERN(__imp__sub_8222DE28);
REX_HOOK_RAW(sub_8222DE28) {
  const uint32_t bullet = ctx.r3.u32, hit = ctx.r4.u32;
  if (bullet && hit && LoadU32(base, hit + 32)) {
    const float at[3] = {LoadF(base, hit), LoadF(base, hit + 4), LoadF(base, hit + 8)};
    float way[3] = {LoadF(base, bullet + 80), LoadF(base, bullet + 84), LoadF(base, bullet + 88)};
    const float speed = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
    if (Place(at) && std::isfinite(speed) && speed > 1.0f) {
      // Its last 30 m: where that runs low through the fog it is parted along it, and holed where it strikes.
      float from[3];
      for (int c = 0; c < 3; ++c) way[c] /= speed, from[c] = at[c] - way[c] * 30.0f;
      native_x_renderer::FogShot(from, at, 5.0f);
      const uint32_t n = g_strikes.fetch_add(1, std::memory_order_relaxed);
      if (n < 12 || n % 2000 == 0)
        REXLOG_INFO("BF fog: bullet strike {} at {:.1f} {:.1f} {:.1f} ({:.0f} m/s)", n + 1, at[0], at[1], at[2], speed);
    }
  }
  __imp__sub_8222DE28(ctx, base);
}
