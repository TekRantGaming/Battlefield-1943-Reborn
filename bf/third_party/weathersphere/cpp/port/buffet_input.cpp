// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// The buffeting's stick nudge (buffet_input.h): a thin C++ face over the Rust core (crates/weathersphere-core/src/
// buffet.rs, through weathersphere.h). D269 (30 Nov 2026), D286 (1 Dec 2026).
#include "buffet_input.h"

#include "weathersphere.h"

namespace weathersphere {

Sticks BuffetSticks(const Sticks& in, double t, float rough) {
  const WsSticks out = ws_buffet_sticks(WsSticks{in.lx, in.ly, in.rx, in.ry}, t, rough);
  Sticks s;
  s.lx = out.lx, s.ly = out.ly, s.rx = out.rx, s.ry = out.ry;
  return s;
}

}  // namespace weathersphere
