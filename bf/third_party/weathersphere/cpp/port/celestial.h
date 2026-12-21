// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
#pragma once

#include <algorithm>
#include <cmath>

namespace weathersphere {

struct SkyDate {
  double latitude;     // degrees, north positive
  double day_of_year;  // 0 at January 1 0h, fractional days, 365.2422 per year
  double hour;         // local apparent solar time, noon on the meridian
  double moon_age;     // days since new moon, 0..29.530588
};

struct SkyPlaces {
  double sun[3];   // from the eye, east, up, north
  double moon[3];
  // The shader must first take v = local.zyx (north, up, east), a right-handed frame.
  // Then q = to_stars (x,y,z,w) gives equatorial X (RA 0h), Y (RA 6h), Z (north):
  // v' = v + 2*cross(q.xyz, cross(q.xyz, v) + q.w*v)
  double to_stars[4];
  double moon_lit;       // lit share of the disc, 0..1
  double moon_north[3];  // unit pole direction in the moon's sky plane
};

inline double MonthMiddle(int month /*1..12*/) {
  constexpr int start[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  return start[month - 1] + 14.5;  // the 15th at noon in a common year
}

// The moon's age on a day of 1943, 0 at 1 January 0h: that year's first new moon was on 6 January at 12:37.
inline double MoonAge1943(double day) { return std::fmod(day - 5.526 + 2.0 * 29.530588, 29.530588); }

inline SkyPlaces PlaceSky(const SkyDate& date) {
  constexpr double rad = 3.14159265358979323846 / 180.0;
  constexpr double tilt = 23.4393 * rad;
  // Freeze the ascending node at its J2000 value since the date carries no year.
  constexpr double node = 125.04 * rad;
  const double days = date.day_of_year - 0.5;  // elements at January 1 noon
  const double mean = 360.0 * days / 365.2422;
  const double anomaly = (357.5291 + mean) * rad;
  const double sun_lon = (280.4665 + mean + 1.9146 * std::sin(anomaly) +
                          0.0200 * std::sin(2.0 * anomaly) + 0.0003 * std::sin(3.0 * anomaly)) * rad;
  const double moon_lon = sun_lon + 360.0 * rad * date.moon_age / 29.530588;
  const double moon_lat = 5.145 * rad * std::sin(moon_lon - node);
  const double ct = std::cos(tilt), st = std::sin(tilt);
  const double sun_ra = std::atan2(ct * std::sin(sun_lon), std::cos(sun_lon));
  const double sidereal = sun_ra + 15.0 * rad * (date.hour - 12.0);
  const double latitude = date.latitude * rad;
  const double cs = std::cos(sidereal), ss = std::sin(sidereal);
  const double cp = std::cos(latitude), sp = std::sin(latitude);

  SkyPlaces sky{};
  // Tilt the ecliptic into the equator, then resolve along the observer's axes.
  const auto local = [&](double x, double y, double z, double out[3]) {
    const double ey = ct * y - st * z, ez = st * y + ct * z;
    const double meridian = cs * x + ss * ey;
    out[0] = -ss * x + cs * ey;
    out[1] = cp * meridian + sp * ez;
    out[2] = -sp * meridian + cp * ez;
  };
  local(std::cos(sun_lon), std::sin(sun_lon), 0.0, sky.sun);
  local(std::cos(moon_lat) * std::cos(moon_lon), std::cos(moon_lat) * std::sin(moon_lon),
        std::sin(moon_lat), sky.moon);
  const double separation = std::cos(moon_lat) * std::cos(moon_lon - sun_lon);
  sky.moon_lit = std::clamp(0.5 * (1.0 - separation), 0.0, 1.0);

  // The lunar equator tilts opposite the orbit about their common node.
  const double pole_tilt = -1.543 * rad;
  local(std::sin(pole_tilt) * std::sin(node), -std::sin(pole_tilt) * std::cos(node),
        std::cos(pole_tilt), sky.moon_north);
  double along = 0.0;
  for (int i = 0; i < 3; ++i) along += sky.moon_north[i] * sky.moon[i];
  const double length = std::sqrt(1.0 - along * along);
  for (int i = 0; i < 3; ++i) sky.moon_north[i] = (sky.moon_north[i] - along * sky.moon[i]) / length;

  // At zero latitude and sidereal angle the three columns are Z, X, Y.
  // Compose Rz(sidereal) Ry(-latitude) with that cyclic permutation.
  const double a = std::cos(0.5 * latitude), b = std::sin(0.5 * latitude);
  const double c = std::cos(0.5 * sidereal), d = std::sin(0.5 * sidereal);
  const double x = 0.5 * (b - a), y = -0.5 * (a + b);
  const double z = -0.5 * (a + b), w = 0.5 * (a - b);
  sky.to_stars[0] = c * x - d * y;
  sky.to_stars[1] = c * y + d * x;
  sky.to_stars[2] = c * z + d * w;
  sky.to_stars[3] = c * w - d * z;
  return sky;
}

// The share of the moon's disc that is lit then.
inline double MoonLit1943(double day) {
  return PlaceSky({0.0, day, 0.0, MoonAge1943(day)}).moon_lit;
}

}  // namespace weathersphere
