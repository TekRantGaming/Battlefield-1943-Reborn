/* SPDX-License-Identifier: LicenseRef-WeatherSphere */
/* WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE. */
/* The C interface linked from C: built and run by CMake when WeatherSphere is the top-level project (ctest). */
#include <stdio.h>
#include <string.h>

#include "weathersphere.h"
#include "weathersphere_notice.h"

/* The NOTICE: the library's (ws_notice), the generated header's and the file's are the same, with the permission line
 * and the ID. */
static int notice_ok(void) {
  static char file[16384];
  size_t n = 0;
  FILE* f = fopen(WS_NOTICE_FILE, "rb");
  if (f) {
    n = fread(file, 1, sizeof file - 1, f);
    fclose(f);
  }
  file[n] = 0;
  const int ok = strcmp(ws_notice_id(), WEATHERSPHERE_NOTICE_ID) == 0 && strncmp(ws_notice_id(), "WS-NOTICE-BF1943-", 17) == 0 &&
                 strlen(ws_notice_id()) == 25 && strstr(ws_notice(), WEATHERSPHERE_NOTICE_LINE) != NULL &&
                 strncmp(WEATHERSPHERE_NOTICE_LINE, "Permission: the Battlefield 1943 Reborn project", 47) == 0 &&
                 strcmp(ws_notice(), WEATHERSPHERE_NOTICE_TEXT) == 0 && strcmp(ws_notice(), file) == 0 &&
                 strstr(file, WEATHERSPHERE_NOTICE_ID) != NULL;
  printf("WeatherSphere %s: %s %s\n", ws_version(), ws_notice_id(), ok ? "(NOTICE matches)" : "(NOTICE does NOT match)");
  return ok;
}

int main(void) {
  if (!notice_ok()) return 2;
  WsWeatherState s = ws_weather_state_default();
  const float calm = (s.wind = 0.0f, ws_wind_speed_ms(&s));
  const float gale = (s.wind = 1.0f, ws_wind_speed_ms(&s));
  const float none = ws_wind_speed_ms(NULL);
  printf("WeatherSphere core %s: calm %.1f m/s, gale %.1f m/s, default %.1f m/s\n", ws_version(), calm, gale, none);
  return (strlen(ws_version()) > 0 && calm == 1.0f && gale == 20.0f && none == 1.0f + 19.0f * 0.3f) ? 0 : 1;
}
