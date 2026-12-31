// What the threads do, and when, for a test (port/renderer/sync/src/timeline.h).
#pragma once

namespace bf::app::render
{

// The game's thread at the beginning of each frame. Does nothing unless BF_RENDER_TIMELINE is set.
void timeline_frame(unsigned long long number);

} // namespace bf::app::render
