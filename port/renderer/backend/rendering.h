// Dynamic rendering on a card whose driver has none (Vulkan 1.1 and 1.2: cards of about 2012 to 2016 whose drivers get
// no new version any more). The antialiasing, the motion blur, the scope, the skins and the overlay draw with it. Here
// its calls become render passes and framebuffers, made once for each set of formats and views. Colour targets only.
#pragma once

#include "vk.h"

namespace bf::render::backend {

// Puts the functions into the device's table. To be called when the driver has none of its own.
void emulate_rendering(VkDevice device, Functions& fn);
// Before the device goes.
void end_rendering(VkDevice device);

}  // namespace bf::render::backend
