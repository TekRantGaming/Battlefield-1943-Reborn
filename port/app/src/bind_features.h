// The renderer's features in the host program (docs/r2d/api.md), as bind_render_draw.cpp and bind_render.cpp hand on
// what the session does not see by itself: the game's Resolves and its Present. The draws and the clears reach the
// features from the session (port/renderer/features/api/session_features.h).
//
// Everything here is called under the session's lock, but features_passed.
#pragma once

#include <cstdint>

namespace bf::render::draw
{
class HostSession;
struct GuestSurface;
struct SessionConfig;
} // namespace bf::render::draw

namespace bf::app::render
{

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// What the features' settings say of the session itself, before it is made: the multisampling (native_x_renderer_msaa)
// and the transparent edges (native_x_renderer_alpha_to_coverage). BF_DRAW_MSAA and BF_DRAW_ALPHA_TO_COVERAGE stand
// above them.
void features_config(bf::render::draw::SessionConfig &config);

// The features linked in join the session. `base` is guest memory. BF_FEATURES=0: none does.
void features_attach(bf::render::draw::HostSession &session, u8 *base);
void features_detach();

// A Resolve of the game's before the session records it. `caller` is the address it returns to, `source` the surface it
// reads, `fetch` the six words of the destination's fetch constant (null: none).
void features_resolve_before(u32 caller, const bf::render::draw::GuestSurface &source, const u32 *fetch, u32 level,
                             u32 slice);
// And after it. True: guest memory from `address` on was cleared, `size` bytes, which the caller announces
// (NativeXRenderer's D165). `place` is where the Resolve stands in the stream (bind_play.h).
bool features_resolve_after(u64 place, u32 &address, u32 &size);

// The texels that the game's own code reads (the undergrowth's masks, NativeXRenderer's D430) are in guest memory for
// every Resolve before `place`. A fence of the game's passes only then. It waits for the graphics card for no other
// work. From any thread, once the stream is played up to `place`, and without the session's lock.
bool features_read_back(u64 place, bool wait);
// The pictures that the game read since the last call: how many, and the milliseconds from the Resolve of each until it
// was in the game's memory, all together and of the slowest one. Any thread.
struct ReadTimes
{
    u64 count = 0;
    double ms = 0.0, longest = 0.0;
};
ReadTimes features_read_times();

// The Present, before the frame's commands are submitted. `number` is that of the game's swap that ended the frame, as
// in the record of long frames; `hud_hidden` counts from the next draw.
void features_present(u64 number, bool hud_hidden);

} // namespace bf::app::render
