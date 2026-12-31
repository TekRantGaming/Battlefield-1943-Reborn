// What really changed between the draws given one after the other, found by comparing all of them: for the check of
// DrawCall::changes (HostDraws::set_check_changes) and for tests that give exact changes.
//
// Plain C++20. Threads: one at a time.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "../../device/src/state.h"
#include "host_draw.h"

namespace bf::render::draw {

class ChangeFinder {
 public:
  // What `call` changed against the call given before: everything for the first one. Keeps a copy of the call.
  DrawChanges find(const DrawCall& call) {
    constexpr size_t kLine = 64;
    static_assert(sizeof(bf::device::Fields) <= 32 * kLine);
    const bf::device::State& state = *call.state;
    const bf::device::Fields& fields = state;
    const uint32_t registers[4] = {call.pixel_loaded, call.program_control, call.context_misc,
                                   call.interpolator_control};
    DrawChanges c;
    if (known_) {
      c.none();
      const auto* const before = reinterpret_cast<const uint8_t*>(&fields_);
      const auto* const now = reinterpret_cast<const uint8_t*>(&fields);
      for (uint32_t line = 0; line * kLine < sizeof(fields); ++line) {
        const size_t at = line * kLine, bytes = std::min(kLine, sizeof(fields) - at);
        if (std::memcmp(before + at, now + at, bytes)) c.lines |= 1u << line;
      }
      for (uint32_t group = 0; group < 128; ++group) {
        if (!std::memcmp(&sent_.constants[16 * group], &state.sent.constants[16 * group], 64)) continue;
        (group < 64 ? c.vertex : c.pixel) |= (uint64_t(1) << 63) >> (group & 63);
      }
      for (uint32_t slot = 0; slot < 32; ++slot) {
        if (std::memcmp(&sent_.fetch[6 * slot], &state.sent.fetch[6 * slot], 24)) c.fetch |= 0x80000000u >> slot;
      }
      c.bool_loop = sent_.bool_loop != state.sent.bool_loop;
      c.clip_planes = sent_.clip_plane != state.sent.clip_plane;
      c.programs = vertex_hash_ != call.vertex_hash || pixel_hash_ != call.pixel_hash ||
                   std::memcmp(registers_, registers, sizeof(registers));
      for (uint32_t i = 0; i < 5; ++i) c.surfaces |= !(surfaces_[i] == call.surfaces[i]);
    }
    known_ = true;
    // With the bytes between the fields, which an assignment may leave out: they are compared too.
    std::memcpy(static_cast<void*>(&fields_), &fields, sizeof(fields));
    sent_ = state.sent;
    vertex_hash_ = call.vertex_hash;
    pixel_hash_ = call.pixel_hash;
    std::memcpy(registers_, registers, sizeof(registers));
    for (uint32_t i = 0; i < 5; ++i) surfaces_[i] = call.surfaces[i];
    return c;
  }
  // A call was given before.
  bool known() const { return known_; }
  void forget() { known_ = false; }

 private:
  bool known_ = false;
  bf::device::Fields fields_;
  bf::device::Sent sent_;
  uint64_t vertex_hash_ = 0, pixel_hash_ = 0;
  uint32_t registers_[4] = {};
  GuestSurface surfaces_[5];
};

}  // namespace bf::render::draw
