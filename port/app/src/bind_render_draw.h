// What the calls of the library (bind_library.cpp) need of the draw path (bind_render_draw.cpp), and the names of the
// library's functions.
#pragma once

#include <cstdint>

namespace bf::device
{
class Guest;
struct State;
} // namespace bf::device
namespace bf::render::draw
{
struct GuestSurface;
} // namespace bf::render::draw

namespace bf::app::render
{

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

// The library's functions that this layer names and that are no entries of the native device.
namespace library
{
constexpr u32 kSwap = 0x82160310;
constexpr u32 kSynchronize = 0x82160848;
constexpr u32 kPresent = 0x82160850;
constexpr u32 kBlockUntilIdle = 0x82165D60;
constexpr u32 kInsertFence = 0x82165DE0;
constexpr u32 kInsertCallback = 0x82165EA8;
constexpr u32 kResolve = 0x821685D0;
constexpr u32 kTextureUnlock = 0x821722D0;
constexpr u32 kSetPredication = 0x82172A28;
constexpr u32 kBeginTiling = 0x82172B98;
constexpr u32 kEndTiling = 0x82172F10;
constexpr u32 kCreateQuery = 0x821734E8;
constexpr u32 kBeginCommandBuffer = 0x82177190;
constexpr u32 kEndCommandBuffer = 0x82177780;
constexpr u32 kSetPredicationWide = 0x82177B58;
constexpr u32 kRunCommandBuffer = 0x82177CF8;
constexpr u32 kFlushCpuRange = 0x82178310;
constexpr u32 kSetShaderGprAllocation = 0x8217B898;
constexpr u32 kClearF = 0x8217F260;
constexpr u32 kBeginVertices = 0x8217F388;
constexpr u32 kDrawVerticesUP = 0x8217F820;
constexpr u32 kDrawVertices = 0x8217F868;
constexpr u32 kDrawIndexedVertices = 0x8217FC58;
} // namespace library

// The five surfaces bound on a device, from the words of their objects. Those that are not bound are left as they are.
// On the device's thread.
void bound_surfaces_of(const bf::device::Guest &guest, const bf::device::State &state,
                       bf::render::draw::GuestSurface (&out)[5]);

// A range of guest memory changed. `source` numbers as bf::resources::Source. Any thread: the reader of the stream
// hears of it before it plays what is written after.
constexpr u32 kSourceFlushedZero = 5, kSourceOther = 7;
void announce_virtual(u32 begin, u32 end, u32 source);
void announce_texture(u32 texture, u8 *base, u32 source);
// The same for the session, under its lock, with an address of the GPU's.
void announce_range_locked(u32 address, u32 size, u32 source);

} // namespace bf::app::render
