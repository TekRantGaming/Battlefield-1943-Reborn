// BF_TEST_CARD: a test's device answers as another card would (../../backend/pretend.h).
#pragma once

#include "../../backend/backend.h"

#include <cstdlib>

#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"  // Windows' C library warns of getenv
#endif
inline void other_card(bf::render::backend::InstanceConfig& config) {
  if (const char* words = std::getenv("BF_TEST_CARD")) config.pretend = words;
}
#ifdef __clang__
#pragma clang diagnostic pop
#endif
