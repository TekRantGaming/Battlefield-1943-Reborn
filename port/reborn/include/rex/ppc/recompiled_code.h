// SDK 0.12's include name for the function table, on our layer. No ReXGlue header is behind it.
//
// Reborn 0.4.8.7 walks the game's function table by SDK 0.12's name. On our runtime the table is the generated one
// of SDK 0.10, which the generated init file hands over in PPCImageConfig.func_mappings. The name below is a
// reference to that pointer. It is constant initialized, so it holds before any static constructor runs, and this
// header defines no table. scripts/ci/check_game_files.py allows the name in this file only (task T-0259).
#pragma once

#include "../../../../runtime/include/rex/image_info.h"

// Defined by the generated init file.
extern const rex::PPCImageInfo PPCImageConfig;

// Guest to host function mappings, ended by a row whose host is null.
inline constinit const PPCFuncMapping *const &kPPCFuncMappings = PPCImageConfig.func_mappings;
