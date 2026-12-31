// An include name of Reborn's code, on our layer (SDK 0.12's name, Reborn 0.4.8.7). No ReXGlue header is behind it.
// The title's database is our reader of title_data.h under SDK 0.12's names.
#pragma once

#include "../../bf/reborn/title_data.h"

namespace rex::filesystem
{
using XDBFSection = ::rex::system::util::XdbfSection;
using XDBFBlock = ::rex::system::util::XdbfBlock;
using IXDBFTitleData = ::rex::system::util::XdbfGameData;
} // namespace rex::filesystem
