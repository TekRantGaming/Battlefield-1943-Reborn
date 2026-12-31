// The render scale and the upscaler follow the settings and the window while the game runs (docs/r2d/temporal.md, "In
// play"): once in a frame, between two of them, what is wanted now is compared with what runs.
//
// The menu writes several settings for one row, and a window that is pulled larger has another size in each frame. So a
// change is taken when it has stood for a moment.
//
// An upscaler whose library does not start changes nothing. One that fails while it runs is given back to the settings:
// Reborn's menu hears of the last one that ran (RebornRender::upscaler_failed).
//
// BF_RENDER_LIVE_SIZES=0: all of it as the start chose it, as before 28 December 2026.
#pragma once

#include "bind_render_session.h"

namespace bf::app::render
{

// The drawing thread, under the session's lock, before the frame's features. The size is that of the picture on the window,
// or of this program's half of it.
void follow_sizes(bf::render::draw::HostSession &session, u32 width, u32 height);

} // namespace bf::app::render
