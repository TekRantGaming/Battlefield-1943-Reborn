// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// ws::Host and ws::Extension (weathersphere/host.h, extension.h) compiled as C++ and exercised: a host from a C table,
// an extension filling its slot of the sky's block at a fill point, and the registry's questions. Built and run by
// CMake when WeatherSphere is the top-level project (ctest).
#include <cstdio>
#include <cstring>

#include "weathersphere/blocks/sky_constants.h"
#include "weathersphere/extension.h"
#include "weathersphere/host.h"

namespace {

const char* Env(void*, const char* name) { return std::strcmp(name, "WS_TEST_SWITCH") == 0 ? "1" : nullptr; }

class Lights final : public ws::Extension {
 public:
  const char* Name() const override { return "test lights"; }
  uint32_t Slots() const override { return 1u << 0; }
  const char* Glsl(const char* point) const override {
    return std::strcmp(point, "sky.fog_ps.functions") == 0 ? "vec3 TestLight() { return vec3(1.0); }\n" : nullptr;
  }
  void Fill(ws::FillPoint point, const ws::FillContext& ctx, void* block, size_t size) override {
    if (point != ws::FillPoint::kLightning || size != sizeof(WsSkyConstants)) return;
    auto* k = static_cast<WsSkyConstants*>(block);
    k->bolt[0] = ctx.sea;
  }
  float SeaGrey(const void*, size_t) const override { return 0.5f; }
  bool WantsPass(ws::Pass pass, const void*, size_t) const override { return pass == ws::Pass::kFog; }
};

}  // namespace

int main() {
  WsHostC c{};
  c.env = Env;
  ws::HostFromC host(c);
  ws::SetHost(&host);
  if (!ws::GetHost()->EnvOn("WS_TEST_SWITCH") || ws::GetHost()->EnvOn("WS_OTHER")) return 1;
  float sea = 0.0f;
  if (ws::GetHost()->SeaLevel(&sea) || ws::GetHost()->Seconds() != 0.0) return 2;  // not given: "not known"

  Lights lights;
  ws::Extensions().Add(&lights);
  ws::Extensions().Add(&lights);  // (once)
  WsSkyConstants k{};
  ws::FillContext ctx;
  ctx.host = ws::GetHost();
  ctx.sea = 12.0f;
  ws::Extensions().Fill(ws::FillPoint::kPalette, ctx, &k, sizeof(k));
  if (k.bolt[0] != 0.0f) return 3;
  ws::Extensions().Fill(ws::FillPoint::kLightning, ctx, &k, sizeof(k));
  if (k.bolt[0] != 12.0f) return 4;
  if (ws::Extensions().All().size() != 1 || ws::Extensions().Slots() != 1u || ws::Extensions().Clash()) return 5;
  if (ws::Extensions().SeaGrey(&k, sizeof(k)) != 0.5f || !ws::Extensions().WantsPass(ws::Pass::kFog, &k, sizeof(k)))
    return 6;
  float x, z, light;
  uint64_t seed;
  if (ws::Extensions().Bolt(ctx, &x, &z, &light, &seed)) return 7;
  ws::Extensions().Remove(&lights);
  if (!ws::Extensions().Empty() || ws::Extensions().SeaGrey(&k, sizeof(k)) != 1.0f) return 8;
  std::printf("ws::Host and ws::Extension: PASS\n");
  return 0;
}
