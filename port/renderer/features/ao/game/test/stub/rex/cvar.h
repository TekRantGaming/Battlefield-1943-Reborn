// A stand in for the SDK's rex/cvar.h in the test of the AO feature's hooks (test_hooks.cpp): GetFlagByName answers
// from a value the test sets, so that ao_glue.cpp builds and runs with no ReXGlue.
#pragma once
#include <string>
#include <string_view>

namespace rex::cvar {

inline std::string& test_hide_hud() {
  static std::string value = "false";
  return value;
}

inline std::string GetFlagByName(std::string_view name) {  // the SDK's signature
  return name == "native_x_renderer_hide_hud" ? test_hide_hud() : std::string();
}

}  // namespace rex::cvar
