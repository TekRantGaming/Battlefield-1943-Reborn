// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// The buffeting's stick nudge (buffet_input.h): a thin C++ face over the Rust core (crates/weathersphere-core/src/
// buffet.rs, through weathersphere.h). D269 (30 Nov 2026), D286 (1 Dec 2026).
#include "buffet_input.h"

#include "weathersphere.h"
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)

namespace weathersphere {

Sticks BuffetSticks(const Sticks& in, double t, float rough) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("port buffet_input"));  // (see NOTICE)
  const WsSticks out = ws_buffet_sticks(WsSticks{in.lx, in.ly, in.rx, in.ry}, t, rough);
  Sticks s;
  s.lx = out.lx, s.ly = out.ly, s.rx = out.rx, s.ry = out.ry;
  return s;
}

}  // namespace weathersphere
