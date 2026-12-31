// Whether one of the game features (features/game/frame.h, GameFeature) is on.
//
// In the program every feature is on, and Reborn's settings decide what it draws, as they do with NativeXRenderer. The
// feature's environment variable set to 0 (BF_FEATURES_AO=0) leaves it out, to see what it does or what it costs.
//
// In the build of a test that asks for its features one by one (BF_FEATURES_CHECK: aa/game/test, ao/game/test), a feature
// stays off until its variable is 1, so that nothing is drawn that was not asked for.
#pragma once
#include <atomic>
#include <cstdlib>

namespace bf::render::features {

inline bool feature_on(const char* variable) {
  const char* v = std::getenv(variable);
#if defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK
  return v && *v == '1';
#else
  return !(v && *v == '0');
#endif
}

// For a measurement in one match: a switch that is told to go by turns asks this, and BF_RENDER_FEEL_WAYS sets it
// (`feature=0`, `feature=1`).
inline std::atomic<bool>& feature_turn() {
  static std::atomic<bool> on{false};
  return on;
}

}  // namespace bf::render::features
