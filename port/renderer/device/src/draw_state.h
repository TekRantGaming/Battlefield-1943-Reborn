// What a draw takes from the native state (task T-0040). T-0041 draws from it.
#pragma once
#include "context.h"

namespace bf::device {

// The masks as a draw finds them.
struct Masks {
  uint64_t vertex = 0, pixel = 0, state = 0, fetch = 0, misc = 0;

  static Masks load(const Guest& g, uint32_t device) {
    return {g.load64(device + at::kVertexConstantsDirty), g.load64(device + at::kPixelConstantsDirty),
            g.load64(device + at::kStateDirty), g.load64(device + at::kFetchDirty),
            g.load64(device + at::kMiscDirty)};
  }
};

// Brings the state up to date for a draw: the GPU ownership path's hand overs in their order, then the kept
// guest data that the masks name, then what follows from the shaders. It stores nothing in
// guest memory and clears no mask: the draw does.
void prepare_draw(Context& c, const Masks& masks);
// Takes what the GPU ownership path handed over so far. prepare_draw does it too. Over the original library
// (bridge and prediction) the engine's words lie in the ring, whose segment can be used again before the next draw.
// So there the host takes them at the next call of the library.
void take_ownership(Context& c);
// A recorded command buffer sends only some of the registers. The others are the running device's at the replay,
// so a recording starts with every word of Sent unknown, and a replay changes only the known ones (T-0044).
constexpr uint32_t kUnsent = 0xFFBAD0ADu;
void start_recording(Sent& sent);
void apply_recording(Sent& sent, const Sent& recorded);
// Only the kept data of `masks`, for a library call that sends it and is no draw (clear, resolve: T-0041).
void send_kept(Context& c, const Masks& masks);

}  // namespace bf::device
