// The loop over one list of draws (bind_library_list.cpp).
#pragma once

#include <cstdint>

#include <bf/runtime/context.h>

namespace bf::app::render
{

// As the game's 0x825B8ED0: the render context, how many draws, their addresses and their kind.
void draw_list(PPCContext &ctx, std::uint8_t *base);
// Whether ours does this one. Else it hands it to the game's function.
bool knows_list(const PPCContext &ctx, std::uint8_t *base);
// From now on ours or the game's own. For ways by turns (BF_RENDER_FEEL_WAYS, `draw_list`).
void draw_lists_ours(bool ours);
// The same at the start, with the player's setting (bf_own_draw_list), and it is told in the log. BF_DRAW_LIST=game or =ours, for
// a test, goes before it.
void draw_lists_start(bool ours);

} // namespace bf::app::render
