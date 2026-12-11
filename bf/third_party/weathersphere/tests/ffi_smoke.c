/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE. */
/* The C interface linked from C: built and run by CMake when WeatherSphere is the top-level project (ctest). */
#include <stdio.h>
#include <string.h>

#include "weathersphere.h"

int main(void) {
  WsWeatherState s = ws_weather_state_default();
  const float calm = (s.wind = 0.0f, ws_wind_speed_ms(&s));
  const float gale = (s.wind = 1.0f, ws_wind_speed_ms(&s));
  const float none = ws_wind_speed_ms(NULL);
  printf("WeatherSphere core %s: calm %.1f m/s, gale %.1f m/s, default %.1f m/s\n", ws_version(), calm, gale, none);
  return (strlen(ws_version()) > 0 && calm == 1.0f && gale == 20.0f && none == 1.0f + 19.0f * 0.3f) ? 0 : 1;
}
