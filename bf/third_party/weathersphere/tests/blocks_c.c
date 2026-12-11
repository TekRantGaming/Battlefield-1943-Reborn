/* SPDX-License-Identifier: MIT OR Apache-2.0 */
/* WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE. */
/* The generated constant blocks compiled as C (their static asserts on every size and offset), and their sizes printed:
   built and run by CMake when WeatherSphere is the top-level project (ctest). */
#include <stdio.h>

#include "weathersphere/blocks/cloud_mass_constants.h"
#include "weathersphere/blocks/sky_constants.h"
#include "weathersphere/blocks/sun_rays_constants.h"

int main(void) {
  printf("WsSkyConstants %u, WsSunRaysConstants %u, WsCloudMassConstants %u bytes\n", (unsigned)sizeof(WsSkyConstants),
         (unsigned)sizeof(WsSunRaysConstants), (unsigned)sizeof(WsCloudMassConstants));
  return sizeof(WsSkyConstants) == 7792 && sizeof(WsSunRaysConstants) == 128 && sizeof(WsCloudMassConstants) == 112 ? 0 : 1;
}
