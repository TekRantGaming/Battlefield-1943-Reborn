// A search for a wrong picture, off in play (bind_render_log.cpp).
#pragma once

#include <cstdint>

namespace bf::render::draw
{
class HostSession;
}

namespace bf::app::render
{

// Whether BF_RENDER_CHECK is on: the session keeps a hash of each texture's guest memory then.
bool check_wanted();
// Memory that the game was given anew, for that check. Any thread.
void log_given(std::uint32_t gpu_address, std::uint32_t size);
// Under the lock: as the session begins, and at each Present before the features' frame is told.
void log_attach_locked(bf::render::draw::HostSession &session);
void log_frame_locked(bf::render::draw::HostSession &session, std::uint64_t frame);

// BF_RENDER_PLACES=<file>,<every so many frames>: what our renderer holds in the graphics card's memory, by kinds, and
// how much of that Windows moved into the PC's memory because the card was full (port/renderer/backend/places.h). It
// waits for the card each time. Under the lock, after the frame's submit.
//
// A developers' build that times the parts of a frame (native_x_renderer_gpu_sections) writes that list into its log by
// itself when the card is slow for five seconds at all but the 3D view, and once more when that is over.
void list_memory_locked(bf::render::draw::HostSession &session, std::uint64_t frame);

} // namespace bf::app::render
