// Our layer's API under NativeXRenderer's include name (task T-0244): a build of Reborn's code on our layer puts this
// folder (port/renderer/features/api/include) where NativeXRenderer's include folder was, and Reborn's files compile
// with no change. compat.h has the rules.
#pragma once
#include "../../compat.h"
