#pragma once
// This PC's hardware and its recommended graphics preset (recommended_settings.h; TekRantGaming, 17 Dec 2026). Read at
// the start from the GPU the game's Vulkan device is made on (gpu_preference.cpp, the list the GPU choice already
// makes) and the processor. Nothing is sent anywhere: it stays on this PC, in the log and the settings page.

#include <string>

#include "recommended_settings.h"

namespace bf1943 {

// The built-in table (bf/hardware/recommended-settings.txt, recommended_table.cpp), read once.
const recommended::Table& RecommendedTable();

// The picture the game starts with, in pixels (game_menu.cpp StartPicture; 0 x 0: not known, 1920 x 1080 is taken).
// Set before the first ThisPc call below to count; later calls change nothing.
void SetStartPicture(int width, int height, bool fill_screen);

// Once per process (later calls give the first answer): the hardware, for the GPU `player_vulkan_device` names (-1:
// the game's own choice), and the recommendation for it at the start's picture, logged with the line that decided.
const recommended::Hardware& ThisPcHardware(int player_vulkan_device = -1);
const recommended::Recommendation& ThisPcRecommendation(int player_vulkan_device = -1);

// The recommendation for this PC at another picture size (the Graphics page's label follows the screen the game is on
// now: TekRantGaming, 17 Dec 2026). The last answer is kept, so asking each frame costs a comparison; logged when the
// size changes. It never changes a setting.
recommended::Recommendation RecommendationAt(int width, int height, bool fill_screen);

// The processor's name, cores and threads (cpuid's brand string; the OS's core count).
void DetectProcessor(std::string* name, int* cores, int* threads);

}  // namespace bf1943
