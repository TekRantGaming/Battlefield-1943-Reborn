// The Direct3D entry points that the native device answers (task T-0040): the 70 rows of port/renderer/surface.tsv, the
// four constant setters that the table lacks (docs/renderer-device.md), the setters of the library's state tables, which
// CreateDevice calls for the defaults, and the two functions that set the defaults.
#pragma once
#include <array>

#include "context.h"
#include "render_states.h"
#include "samplers.h"

namespace bf::device {

using EntryFn = uint64_t (*)(Context&, const Args&);

enum class Returns : uint8_t { kNothing, kWord };

enum class Kind : uint8_t {
  kState,
  // It allocates. The observer predicts only the setters inside it.
  kLifecycle,
  // The bridge also runs the original after ours, for packets the library's draws need. Its stores are the same.
  kPackets,
};

struct Entry {
  uint32_t address;
  const char* name;
  EntryFn run;
  Returns returns;
  Kind kind;
  bool device_first;  // r3 is the device: all but CreateDevice and AddRef
};

// The entries that are neither a render state nor a sampler state.
#define BF_DEVICE_ENTRIES(X) \
  X(SetSwapCallback) X(SetScissorRect) X(SetViewport) X(SetIndices) X(SetRenderTarget) X(SetDepthStencilSurface) \
  X(GetRenderTarget) X(GetDepthStencilSurface) X(SetClipPlane) X(SetStreamSource) X(CreateDevice) \
  X(ReleaseDevice) X(AcquireThreadOwnership) X(ReleaseThreadOwnership) X(ResetBindings) X(SetBlockCallback) \
  X(StateDefaults) X(SetTexture) X(AddRef) X(SetVertexShaderConstantF) X(SetPixelShaderConstantF) \
  X(SetVertexShaderConstantB) X(SetPixelShaderConstantB) X(SetVertexShaderConstantI) X(SetPixelShaderConstantI) \
  X(SetPixelShader) X(SetVertexShader) X(SetVertexDeclaration) X(RegisterDefaults) X(GpuDisownAll) \
  X(GpuBeginShaderConstantF4) X(GpuLoadShaders)

namespace entry {

#define BF_DEVICE_DECLARE(name) uint64_t name(Context& c, const Args& a);
BF_DEVICE_ENTRIES(BF_DEVICE_DECLARE)
#undef BF_DEVICE_DECLARE

}  // namespace entry

constexpr Entry entry_setter(uint32_t address, const char* name, EntryFn run, Kind kind = Kind::kState) {
  return {address, name, run, Returns::kNothing, kind, true};
}
constexpr Entry entry_getter(uint32_t address, const char* name, EntryFn run, bool device_first = true) {
  return {address, name, run, Returns::kWord, Kind::kState, device_first};
}
constexpr Entry entry_life(uint32_t address, const char* name, EntryFn run, bool device_first) {
  return {address, name, run, Returns::kWord, Kind::kLifecycle, device_first};
}

inline constexpr auto kEntries = std::to_array<Entry>({
#define BF_RENDER(address, name) entry_setter(0x##address, #name, render::name),
    BF_DEVICE_RENDER_STATES(BF_RENDER)
#undef BF_RENDER
#define BF_SAMPLER(address, name) entry_setter(0x##address, #name, sampler::name),
    BF_DEVICE_SAMPLER_STATES(BF_SAMPLER)
#undef BF_SAMPLER
    entry_setter(0x82160FF0, "SetSwapCallback", entry::SetSwapCallback),
    entry_setter(0x82163A10, "SetScissorRect", entry::SetScissorRect),
    entry_setter(0x82163B08, "SetViewport", entry::SetViewport),
    entry_setter(0x82163B88, "SetIndices", entry::SetIndices),
    entry_setter(0x82163C18, "SetRenderTargetAlias", entry::SetRenderTarget),
    entry_setter(0x82163C20, "SetRenderTarget", entry::SetRenderTarget),
    entry_setter(0x82163F70, "SetDepthStencilSurface", entry::SetDepthStencilSurface),
    entry_getter(0x82164248, "GetRenderTarget", entry::GetRenderTarget),
    entry_getter(0x82164288, "GetDepthStencilSurface", entry::GetDepthStencilSurface),
    entry_setter(0x82164460, "SetClipPlane", entry::SetClipPlane),
    entry_setter(0x821644B0, "SetStreamSource", entry::SetStreamSource),
    entry_life(0x8216B890, "CreateDevice", entry::CreateDevice, false),
    entry_life(0x8216B9D0, "ReleaseDevice", entry::ReleaseDevice, true),
    entry_setter(0x8216BA28, "AcquireThreadOwnership", entry::AcquireThreadOwnership),
    entry_setter(0x8216BA68, "ReleaseThreadOwnership", entry::ReleaseThreadOwnership),
    entry_setter(0x8216BB10, "ResetBindings", entry::ResetBindings),
    entry_setter(0x8216BD20, "SetBlockCallback", entry::SetBlockCallback),
    entry_setter(0x8216BD28, "StateDefaults", entry::StateDefaults),
    entry_setter(0x82172788, "SetTexture", entry::SetTexture),
    entry_getter(0x821763C8, "AddRef", entry::AddRef, false),
    entry_setter(0x8217AD60, "SetVertexShaderConstantF", entry::SetVertexShaderConstantF),
    entry_setter(0x8217AE38, "SetPixelShaderConstantF", entry::SetPixelShaderConstantF),
    entry_setter(0x8217AF10, "SetVertexShaderConstantB", entry::SetVertexShaderConstantB),
    entry_setter(0x8217AF70, "SetPixelShaderConstantB", entry::SetPixelShaderConstantB),
    entry_setter(0x8217AFD0, "SetVertexShaderConstantI", entry::SetVertexShaderConstantI),
    entry_setter(0x8217B020, "SetPixelShaderConstantI", entry::SetPixelShaderConstantI),
    entry_setter(0x8217B198, "SetPixelShader", entry::SetPixelShader),
    entry_setter(0x8217B540, "SetVertexShader", entry::SetVertexShader),
    entry_setter(0x8217B710, "SetVertexDeclaration", entry::SetVertexDeclaration),
    entry_setter(0x8217C208, "RegisterDefaults", entry::RegisterDefaults, Kind::kPackets),
    entry_setter(0x82180200, "GpuDisownAll", entry::GpuDisownAll),
    entry_getter(0x82180220, "GpuBeginShaderConstantF4", entry::GpuBeginShaderConstantF4),
    entry_setter(0x821802A8, "GpuLoadShaders", entry::GpuLoadShaders),
});

// The entry at an address, for a hook: it calls the function straight, with no look into a table.
consteval Entry entry_at(uint32_t address) {
  for (const Entry& e : kEntries) {
    if (e.address == address) return e;
  }
  throw "no entry of the library is there";
}

// Every entry, sorted by address.
const Entry* entries(uint32_t& count);
const Entry* find_entry(uint32_t address);

}  // namespace bf::device
