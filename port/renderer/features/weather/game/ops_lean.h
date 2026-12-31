// The savings of Reborn Operations that are not bit equal with the original (docs/r2d/reborn-ops-speed.md). On in every
// graphics preset since 27 December 2026: TekRantGaming has seen the comparison pictures and asked for them. (The haze in half
// of the pixels is not among them: fog_settings.h.)
#pragma once
#include <cstdlib>
#include <initializer_list>

namespace bf::render::features {

// THE ONE LINE: false turns all of them off for every player.
inline constexpr bool kOpsLean = true;

// The saving's own variable decides (0 or 1); without it BF_FEATURES_OPS_LEAN, for all of them; without that kOpsLean.
inline bool ops_lean(const char* variable) {
  for (const char* const name : {variable, "BF_FEATURES_OPS_LEAN"})
    if (const char* v = std::getenv(name); v && (*v == '0' || *v == '1')) return *v == '1';
  return kOpsLean;
}

}  // namespace bf::render::features
