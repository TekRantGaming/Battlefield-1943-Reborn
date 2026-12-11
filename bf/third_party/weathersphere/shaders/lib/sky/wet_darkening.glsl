// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
// lib/sky/wet_darkening.glsl: BF1943 NativeXRenderer sky.cpp's kWetPS and kFogPS (D315): how much darker a wet
// surface is. Functions only (no bindings, no main).
//
// A film of water over a surface is a clear coat on it, and the darkening is OpenPBR Surface's coat darkening
// (OpenPBR Surface specification 1.1, Academy Software Foundation, section Coat > Darkening; the formulas only, our
// own code). Light leaving the surface into the film comes back to it by the film's inside reflection, a share K of
// it, and the surface takes some of it again each time:
//   darkening = (1 - K) / (1 - E_b K)
// E_b the surface's own reflectance (its albedo). For a rough surface (ground, sand, concrete, painted metal; the
// spec's dielectric base roughness r_d stays near 1 whatever the gloss) K = K_r = 1 - (1 - E_F(eta)) / eta^2, E_F the
// film's Fresnel factor averaged over the hemisphere; water's eta 1.33 (the spec's example water) gives E_F 0.0659 and
// K_r 0.472 (the form Lekner and Dorf 1988 found for wet sand). So white stays white, sand (0.4) keeps 65%, dark soil
// (0.1) 55%: the darker a surface, the more of its colour the water takes, and per colour channel the weaker
// channels lose more, so a wet surface is darker and more saturated, as wet sand and wet paint are.
// WET_DARKENING (the spec's coat_darkening, 0 to 1) scales it: 1 the physical darkening.

#ifndef WET_DARKENING
#define WET_DARKENING 1.0
#endif
const float kWaterFilmK = 0.47195;

// The share of its light a surface of reflectance e (linear, per channel) keeps when soaked.
vec3 WetKeep(vec3 e) {
  vec3 d = (1.0 - kWaterFilmK) / (1.0 - clamp(e, 0.0, 1.0) * kWaterFilmK);
  return mix(vec3(1.0), d, WET_DARKENING);
}

// The same for a colour stored gamma-encoded (the game's 8-bit colour textures: 2.2): the factor for the stored
// values, as wet as `wet` (0 dry, 1 soaked).
vec3 WetKeepEncoded(vec3 c, float wet) {
  vec3 e = pow(clamp(c, 0.0, 1.0), vec3(2.2));
  return pow(mix(vec3(1.0), WetKeep(e), clamp(wet, 0.0, 1.0)), vec3(1.0 / 2.2));
}
