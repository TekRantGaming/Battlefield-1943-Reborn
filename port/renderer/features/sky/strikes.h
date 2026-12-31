// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and its NOTICE.
//
// The measured strikes' places (D439, D440): from 0.4.8.12's renderer.cpp. Each strike's heading is latched when it is
// first seen, keyed by its start, so it stays where it struck as the camera turns. The sky's flash, the thunder and the
// bolts drawn as particles all place a strike here.
#pragma once

#include "weathersphere.h"

namespace bf::render::weather {

// The eye, its heading and the clouds' base this frame: what a strike seen now is placed from.
void SetStrikeView(const float eye[3], const float forward[3], float cloud_base);
// A strike's place, latched as first seen; placed from this eye and heading when it is new.
void PlaceStrike(const WsParityStrike& strike, const float eye[3], const float forward[3], float cloud_base, float out[3]);
// The same from the view last set, with that view's eye; false while no view has been seen.
bool ParityStrikeAt(const WsParityStrike& strike, float place[3], float eye[3]);

}  // namespace bf::render::weather
