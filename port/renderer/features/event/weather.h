// The Christmas event's weather (NativeXRenderer's ChristmasWorld and ChristmasWeather, D317).
#pragma once

#include "../api/api.h"

namespace bf::render::event {

// While the event is on, the world as the frame draws it: the hour, clouds, weather, fog and wind.
void christmas_world(api::WorldState& world);
// And the snow's three quantities: the temperature, the lying cover and the snow that falls here.
void christmas_snow(double* temperature, double* snow_cover, double* rain_here);

}  // namespace bf::render::event
