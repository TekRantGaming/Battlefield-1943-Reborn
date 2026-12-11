/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE. */
/* The host's C table (weathersphere/host.h) compiled as C and filled: built and run by CMake when WeatherSphere is the
   top-level project (ctest). */
#include <stdio.h>
#include <string.h>

#include "weathersphere/host.h"

static double Seconds(void* user) { return *(double*)user; }
static int Sea(void* user, float* metres) {
  (void)user;
  *metres = 173.0f;
  return 1;
}

int main(void) {
  double clock = 12.5;
  WsHostC host;
  float sea = 0.0f;
  memset(&host, 0, sizeof(host));
  host.user = &clock;
  host.seconds = Seconds;
  host.sea_level = Sea;
  if (host.seconds(host.user) != 12.5 || !host.sea_level(host.user, &sea) || sea != 173.0f) return 1;
  printf("WsHostC %u bytes, WsHostCamera %u bytes\n", (unsigned)sizeof(WsHostC), (unsigned)sizeof(WsHostCamera));
  return sizeof(WsHostCamera) == 30 * 4 ? 0 : 1;
}
