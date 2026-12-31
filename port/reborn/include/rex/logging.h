// An include name of Reborn's code, on our layer. No ReXGlue header is behind it.
#pragma once

#include "../bf/reborn/log.h"

// SDK 0.10's rex/logging.h also brought fmt, and Reborn 0.4.8.7's files rely on it (fmt::format without an include
// of their own). Reborn 0.4.8.7 has no fmt library: its src/compat/fmt/format.h maps fmt onto std::format, and that
// is the header found here (task T-0243: compat/fmt builds on our layer; compat comes after our include roots).
#include <fmt/format.h>
