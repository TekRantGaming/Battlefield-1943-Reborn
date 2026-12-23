// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
#include "celestial.h"

#include <cstdio>

namespace {

constexpr double rad = 3.14159265358979323846 / 180.0;
int failures = 0;

void Check(bool ok, const char* name) {
  if (!ok) {
    std::printf("FAIL: %s\n", name);
    ++failures;
  }
}

double Dot(const double a[3], const double b[3]) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

double Elevation(const double v[3]) {
  return std::asin(std::clamp(v[1], -1.0, 1.0)) / rad;
}

// Apply the conjugate with the shader's formula, then undo the swizzle.
void FromStars(const double q[4], const double v[3], double local[3]) {
  double t[3];
  for (int i = 0; i < 3; ++i) {
    const int j = (i + 1) % 3, k = (i + 2) % 3;
    t[i] = q[j] * v[k] - q[k] * v[j] - q[3] * v[i];
  }
  for (int i = 0; i < 3; ++i) {
    const int j = (i + 1) % 3, k = (i + 2) % 3;
    local[2 - i] = v[i] + 2.0 * (q[j] * t[k] - q[k] * t[j]);
  }
}

}  // namespace

int main() {
  using namespace weathersphere;
  constexpr double march = 78.5, june = 171.5, september = 264.5, december = 354.5;
  // At the equator the north component is the sine of declination.
  const auto declination = [](double day) {
    return std::asin(PlaceSky({0.0, day, 12.0, 0.0}).sun[2]) / rad;
  };
  Check(std::abs(declination(march)) < 0.6, "March equinox declination");
  Check(std::abs(declination(june) - 23.4393) < 0.6, "June solstice declination");
  Check(std::abs(declination(september)) < 0.6, "September equinox declination");
  Check(std::abs(declination(december) + 23.4393) < 0.6, "December solstice declination");
  Check(std::abs(Elevation(PlaceSky({19.3, june, 12.0, 0.0}).sun) - 85.8607) < 0.6,
        "June 21 noon elevation");
  Check(std::abs(Elevation(PlaceSky({19.3, december, 12.0, 0.0}).sun) - 47.2607) < 0.6,
        "December 21 noon elevation");
  const auto dawn = PlaceSky({19.3, march, 6.0, 0.0});
  Check(dawn.sun[0] > std::cos(0.6 * rad) && std::abs(Elevation(dawn.sun)) < 0.6,
        "equinox sunrise due east");

  const auto full = PlaceSky({19.3, june, 21.0, 14.765});
  Check(Dot(full.sun, full.moon) < -std::cos(6.0 * rad), "full moon opposite sun");
  Check(full.moon_lit > 0.99, "full moon illumination");
  Check(PlaceSky({19.3, june, 12.0, 0.0}).moon_lit < 0.01, "new moon illumination");
  const auto quarter = PlaceSky({19.3, march, 0.0, 29.530588 / 4.0});
  Check(std::abs(quarter.moon_lit - 0.5) < 0.06, "first quarter illumination");
  Check(quarter.moon[0] < 0.0 && std::abs(Elevation(quarter.moon)) < 15.0 &&
            PlaceSky({19.3, march, 23.0, 29.530588 / 4.0}).moon[1] > 0.0 &&
            PlaceSky({19.3, march, 1.0, 29.530588 / 4.0}).moon[1] < 0.0,
        "first quarter sets near midnight");
  Check(std::abs(Dot(full.moon_north, full.moon)) < 1e-12, "moon north in sky plane");
  Check(std::abs(Dot(full.moon_north, full.moon_north) - 1.0) < 1e-12, "unit moon north");

  const auto night = PlaceSky({19.3, MonthMiddle(12), 0.0, 0.0});
  const double pole[] = {0.0, 0.0, 1.0};
  double local[3];
  FromStars(night.to_stars, pole, local);
  Check(std::abs(Elevation(local) - 19.3) < 1e-9, "pole elevation equals latitude");
  Check(std::abs(local[0]) < 1e-12 && local[2] > 0.0, "pole due north");
  const double ra = 84.0 * rad, dec = -1.2 * rad;
  const double belt[] = {std::cos(dec) * std::cos(ra), std::cos(dec) * std::sin(ra), std::sin(dec)};
  FromStars(night.to_stars, belt, local);
  Check(std::abs(local[0]) < std::sin(5.0 * rad) && local[1] > 0.9, "December midnight Orion transit");
  Check(PlaceSky({-9.5, december, 12.0, 0.0}).sun[2] < 0.0, "southern December noon sun south");
  Check(PlaceSky({-9.5, june, 12.0, 0.0}).sun[2] > 0.0, "southern June noon sun north");
  return failures ? 1 : 0;
}
