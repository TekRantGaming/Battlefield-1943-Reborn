// The entry points that are neither a render state nor a sampler state (task T-0040), and the table by address, for the
// comparison with the original.
#include "entries.h"

#include <algorithm>
#include <array>

#include "constants.h"
#include "lifecycle.h"
#include "render_states.h"
#include "samplers.h"

namespace bf::device {
namespace entry {

#define BF_ENTRY(name) uint64_t name([[maybe_unused]] Context& c, [[maybe_unused]] const Args& a)

BF_ENTRY(SetSwapCallback) {
  c.guest.store32(c.device() + at::kSwapCallback, a.w(1));
  return 0;
}

BF_ENTRY(SetBlockCallback) {
  c.guest.store32(c.device() + at::kBlockCallback, a.w(2));
  return 0;
}

BF_ENTRY(SetScissorRect) {
  const uint32_t rect = a.w(1);
  uint32_t edge[4];
  for (uint32_t i = 0; i < 4; ++i) edge[i] = c.guest.load32(rect + 4 * i);
  set_scissor(c, edge[0], edge[1], edge[2], edge[3]);
  return 0;
}

BF_ENTRY(GetRenderTarget) {
  const uint32_t surface = c.get(c.state.targets.surface, a.w(1));
  if (surface) add_reference(c, surface);
  return surface;
}

BF_ENTRY(GetDepthStencilSurface) {
  const uint32_t surface = c.state.targets.surface.value[kDepthSurface];
  if (surface) add_reference(c, surface);
  return surface;
}

BF_ENTRY(CreateDevice) { return create_device(c, a); }
BF_ENTRY(ReleaseDevice) { return release_device(c); }
BF_ENTRY(AddRef) { return add_reference(c, a.w(0)); }
BF_ENTRY(GpuBeginShaderConstantF4) { return begin_constant_write(c, a.w(1), a.w(2), a.w(3)); }

#define BF_CALL(name, ...) \
  BF_ENTRY(name) { \
    __VA_ARGS__; \
    return 0; \
  }

BF_CALL(SetViewport, set_viewport(c, a.w(1)))
BF_CALL(SetIndices, set_indices(c, a.w(1)))
BF_CALL(SetRenderTarget, set_render_target(c, a.w(1), a.w(2)))
BF_CALL(SetDepthStencilSurface, set_depth_surface(c, a.w(1)))
BF_CALL(SetClipPlane, set_clip_plane(c, a.w(1), a.w(2)))
BF_CALL(SetStreamSource, set_stream(c, a.w(1), a.w(2), a.w(3)))
BF_CALL(AcquireThreadOwnership, acquire_thread(c))
BF_CALL(ReleaseThreadOwnership, release_thread(c))
BF_CALL(ResetBindings, reset_bindings(c))
BF_CALL(StateDefaults, state_defaults(c))
BF_CALL(RegisterDefaults, register_defaults(c))
BF_CALL(SetTexture, set_texture(c, a.w(1), a.w(2), a.r[3]))
BF_CALL(SetVertexShaderConstantF,
        set_float_constants(c, at::kVertexConstants, at::kVertexConstantsDirty, a.w(1), a.w(2), a.w(3), a.r[4]))
BF_CALL(SetPixelShaderConstantF,
        set_float_constants(c, at::kPixelConstants, at::kPixelConstantsDirty, a.w(1), a.w(2), a.w(3), a.r[4]))
BF_CALL(SetVertexShaderConstantB, set_bool_constants(c, at::kBoolLoopConstants, a.w(1), a.w(2), a.w(3)))
BF_CALL(SetPixelShaderConstantB, set_bool_constants(c, at::kBoolLoopConstants + 16, a.w(1), a.w(2), a.w(3)))
BF_CALL(SetVertexShaderConstantI, set_loop_constants(c, at::kBoolLoopConstants + 32, a.w(1), a.w(2), a.w(3)))
BF_CALL(SetPixelShaderConstantI, set_loop_constants(c, at::kBoolLoopConstants + 96, a.w(1), a.w(2), a.w(3)))
BF_CALL(SetPixelShader, set_pixel_shader(c, a.w(1)))
BF_CALL(SetVertexShader, set_vertex_shader(c, a.w(1)))
BF_CALL(SetVertexDeclaration, set_declaration(c, a.w(1)))
BF_CALL(GpuDisownAll, disown_all(c))
BF_CALL(GpuLoadShaders, load_shaders(c, a.w(1), a.w(2), a.w(3)))

#undef BF_CALL
#undef BF_ENTRY

}  // namespace entry

namespace {

constexpr auto kSorted = [] {
  auto list = kEntries;
  std::sort(list.begin(), list.end(), [](const Entry& x, const Entry& y) { return x.address < y.address; });
  return list;
}();

}  // namespace

const Entry* entries(uint32_t& count) {
  count = uint32_t(kSorted.size());
  return kSorted.data();
}

const Entry* find_entry(uint32_t address) {
  const auto found = std::lower_bound(kSorted.begin(), kSorted.end(), address,
                                      [](const Entry& e, uint32_t value) { return e.address < value; });
  return found != kSorted.end() && found->address == address ? &*found : nullptr;
}

}  // namespace bf::device
