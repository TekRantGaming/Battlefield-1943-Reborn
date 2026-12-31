// The reference side of the test of the resolve registry (task T-0041). Built only by run.py: it includes files
// run.py takes from NativeXRenderer in local/reborn into the ignored build folder (never committed):
//   nxr_render_scale.inc        RenderScale (scale.h)
//   nxr_resolved_decl.inc       Freed, ResolvedTexture and ResolvedTextures (targets.h)
//   nxr_host_texture_format.inc HostTextureFormat (targets.cpp)
//   nxr_resolved_impl.inc       targets.cpp from ResolvedTexture::SliceView to its end, without the two functions of
//                               RenderTargets there (bytes and EndFrame)
//   nxr_resolve_guest_bytes.inc ResolveGuestBytes (renderer.cpp)
// The one change made to the text: rex::memory:: is fake_memory:: (the stand ins below), since the SDK's headers this
// file includes declare a namespace of that name.
//
// Stand ins written here from reading, for what that code calls:
// - DiligentCore: the texture and view descriptions, textures that keep their description and make their views, a
//   device that makes them, and GetMipLevelProperties for mip 0 of the uncompressed formats HostTextureFormat gives
//   (width times height times the texel size of DiligentCore's format table).
// - The SDK's memory: the invalidation callback kept for the test to call, TranslatePhysical into the test's buffer,
//   and three heaps for the views of physical memory at 0xA0000000, 0xC0000000 and 0xE0000000 (that one from 0x1000),
//   readable and writable where the test's allocation says so.
// - GuestMemory: memory() and ResolveWritten, which only counts.
// - XXH3_64bits: a 64 bit FNV-1a (only equality is used), and the log macros: nothing.
// FormatInfo and GetGuestTextureLayout are the SDK's own (info_formats.cpp and util.cpp, linked).
// A .cc file and not a .cpp, because the compile check cannot reach that folder.
#include "reference_resolved_textures.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <rex/graphics/pipeline/texture/info.h>
#include <rex/graphics/pipeline/texture/util.h>
#include <rex/graphics/xenos.h>

namespace rex {
// The SDK declares it in math.h and defines it in a file the test does not build.
uint8_t lzcnt(uint32_t v) { return v ? uint8_t(__builtin_clz(v)) : 32; }
}  // namespace rex

#define REXLOG_INFO(...) ((void)0)
#define REXLOG_WARN(...) ((void)0)

namespace Diligent {
enum TEXTURE_FORMAT : int {
  TEX_FORMAT_UNKNOWN,
  TEX_FORMAT_R8_UNORM,
  TEX_FORMAT_RG8_UNORM,
  TEX_FORMAT_RGBA8_UNORM,
  TEX_FORMAT_RGB10A2_UNORM,
  TEX_FORMAT_R11G11B10_FLOAT,
  TEX_FORMAT_R16_UNORM,
  TEX_FORMAT_RG16_UNORM,
  TEX_FORMAT_RGBA16_UNORM,
  TEX_FORMAT_R16_FLOAT,
  TEX_FORMAT_RG16_FLOAT,
  TEX_FORMAT_RGBA16_FLOAT,
  TEX_FORMAT_R32_FLOAT,
  TEX_FORMAT_RG32_FLOAT,
  TEX_FORMAT_RGBA32_FLOAT,
};
enum RESOURCE_DIMENSION {
  RESOURCE_DIM_UNDEFINED,
  RESOURCE_DIM_TEX_2D,
  RESOURCE_DIM_TEX_2D_ARRAY,
  RESOURCE_DIM_TEX_CUBE,
  RESOURCE_DIM_TEX_3D,  // for the placeholders of Textures (nxr_texture_views.cc)
};
enum USAGE { USAGE_DEFAULT, USAGE_IMMUTABLE };
enum BIND_FLAGS : uint32_t { BIND_NONE = 0, BIND_SHADER_RESOURCE = 8, BIND_RENDER_TARGET = 16 };
inline BIND_FLAGS operator|(BIND_FLAGS a, BIND_FLAGS b) { return BIND_FLAGS(uint32_t(a) | uint32_t(b)); }
enum TEXTURE_VIEW_TYPE { TEXTURE_VIEW_UNDEFINED, TEXTURE_VIEW_SHADER_RESOURCE, TEXTURE_VIEW_RENDER_TARGET };

struct TextureDesc {
  const char* Name = nullptr;
  RESOURCE_DIMENSION Type = RESOURCE_DIM_UNDEFINED;
  uint32_t Width = 0, Height = 0, ArraySize = 1;
  TEXTURE_FORMAT Format = TEX_FORMAT_UNKNOWN;
  uint32_t MipLevels = 1, SampleCount = 1;
  BIND_FLAGS BindFlags = BIND_NONE;
  USAGE Usage = USAGE_DEFAULT;
  uint32_t GetArraySize() const { return ArraySize; }
};
// The initial data of a texture (the placeholders of Textures): not kept.
struct TextureSubResData {
  const void* pData = nullptr;
  uint64_t Stride = 0, DepthStride = 0;
};
struct TextureData {
  TextureSubResData* pSubResources = nullptr;
  uint32_t NumSubresources = 0;
};
struct TextureViewDesc {
  TEXTURE_VIEW_TYPE ViewType = TEXTURE_VIEW_UNDEFINED;
  RESOURCE_DIMENSION TextureDim = RESOURCE_DIM_UNDEFINED;
  uint32_t FirstArraySlice = 0, NumArraySlices = 0;
};

template <typename T>
class RefCntAutoPtr {
 public:
  RefCntAutoPtr() = default;
  operator T*() const { return p_.get(); }
  T* operator->() const { return p_.get(); }
  RefCntAutoPtr* operator&() { return this; }
  void Release() { p_.reset(); }
  void Attach(T* p) { p_.reset(p); }

 private:
  std::shared_ptr<T> p_;
};

struct ITextureView {
  TextureViewDesc desc;
};
struct ITexture {
  TextureDesc desc;
  RefCntAutoPtr<ITextureView> default_srv;
  const TextureDesc& GetDesc() const { return desc; }
  ITextureView* GetDefaultView(TEXTURE_VIEW_TYPE type) { return type == TEXTURE_VIEW_SHADER_RESOURCE ? default_srv : nullptr; }
  void CreateView(const TextureViewDesc& d, RefCntAutoPtr<ITextureView>* out) {
    auto* v = new ITextureView;
    v->desc = d;
    out->Attach(v);
  }
};
struct IRenderDevice {
  uint64_t created = 0;
  void CreateTexture(const TextureDesc& d, const void*, RefCntAutoPtr<ITexture>* out) {
    auto* t = new ITexture;
    t->desc = d;
    t->desc.Name = nullptr;  // the name's string is gone after the call
    t->default_srv.Attach(new ITextureView);
    out->Attach(t);
    ++created;
  }
};

uint32_t TexelBytes(TEXTURE_FORMAT format) {
  switch (format) {
    case TEX_FORMAT_R8_UNORM:
      return 1;
    case TEX_FORMAT_RG8_UNORM:
    case TEX_FORMAT_R16_UNORM:
    case TEX_FORMAT_R16_FLOAT:
      return 2;
    case TEX_FORMAT_RGBA8_UNORM:
    case TEX_FORMAT_RGB10A2_UNORM:
    case TEX_FORMAT_R11G11B10_FLOAT:
    case TEX_FORMAT_RG16_UNORM:
    case TEX_FORMAT_RG16_FLOAT:
    case TEX_FORMAT_R32_FLOAT:
      return 4;
    case TEX_FORMAT_RGBA16_UNORM:
    case TEX_FORMAT_RGBA16_FLOAT:
    case TEX_FORMAT_RG32_FLOAT:
      return 8;
    case TEX_FORMAT_RGBA32_FLOAT:
      return 16;
    default:
      return 0;
  }
}
struct MipLevelProperties {
  uint64_t MipSize = 0;
};
MipLevelProperties GetMipLevelProperties(const TextureDesc& desc, uint32_t mip) {
  MipLevelProperties p;
  if (mip == 0) p.MipSize = uint64_t(desc.Width) * desc.Height * TexelBytes(desc.Format);
  return p;
}
}  // namespace Diligent

namespace fake_memory {
enum class PageAccess { kNoAccess, kReadOnly, kReadWrite };
struct Test {
  const uint8_t* data = nullptr;
  uint64_t size = 0;
  ref_resolved::Allocated allocated = nullptr;
  using Callback = std::pair<uint32_t, uint32_t> (*)(void*, uint32_t, uint32_t, bool);
  Callback callback = nullptr;
  void* context = nullptr;
};
Test g_test;
struct BaseHeap {
  uint32_t base, physical_offset;
  PageAccess QueryRangeAccess(uint32_t low, uint32_t high) const {
    const uint32_t first = low - base + physical_offset, last = high - base + physical_offset;
    return g_test.allocated && g_test.allocated(first, last) ? PageAccess::kReadWrite : PageAccess::kNoAccess;
  }
};
BaseHeap g_heaps[3] = {{0xA0000000u, 0}, {0xC0000000u, 0}, {0xE0000000u, 0x1000}};
class Memory {
 public:
  void* RegisterPhysicalMemoryInvalidationCallback(Test::Callback callback, void* context) {
    g_test.callback = callback;
    g_test.context = context;
    return &g_test;
  }
  void UnregisterPhysicalMemoryInvalidationCallback(void*) { g_test.callback = nullptr; }
  template <typename T>
  T TranslatePhysical(uint32_t address) {
    return g_test.data ? T(g_test.data + address) : T(nullptr);
  }
  BaseHeap* LookupHeap(uint32_t address) {
    for (BaseHeap& h : g_heaps) {
      if (address >= h.base && address - h.base < 0x20000000u) return &h;
    }
    return nullptr;
  }
};
}  // namespace fake_memory

namespace native_x_renderer {
class GuestMemory {
 public:
  fake_memory::Memory& memory() { return memory_; }
  void ResolveWritten(uint32_t, uint32_t) { ++resolve_written; }
  uint64_t resolve_written = 0;

 private:
  fake_memory::Memory memory_;
};
}  // namespace native_x_renderer

inline uint64_t XXH3_64bits(const void* data, size_t size) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 1099511628211ull;
  return h ^ size;
}

namespace native_x_renderer {
using namespace Diligent;
namespace xenos = rex::graphics::xenos;
#include "nxr_render_scale.inc"
#include "nxr_resolved_decl.inc"
#include "nxr_host_texture_format.inc"
#include "nxr_resolved_impl.inc"
#include "nxr_resolve_guest_bytes.inc"
}  // namespace native_x_renderer

namespace ref_resolved {
namespace {
namespace nxr = native_x_renderer;
Diligent::IRenderDevice g_device;
std::unique_ptr<nxr::ResolvedTextures> g_resolved;
nxr::GuestMemory g_memory;

State state_of(const nxr::ResolvedTexture* t) {
  State s;
  if (!t) return s;
  s.found = true;
  s.width = t->width, s.height = t->height, s.slices = t->slices;
  s.guest_width = t->guest_width, s.guest_height = t->guest_height, s.guest_format = t->guest_format;
  s.address = t->address, s.guest_bytes = t->guest_bytes;
  s.scale_x = t->scale.x, s.scale_y = t->scale.y;
  s.cube = t->cube, s.shadow = t->shadow, s.invalidated = t->invalidated, s.watched = t->watched;
  s.last_resolve = t->last_resolve, s.last_used = t->last_used, s.last_resolve_frame = t->last_resolve_frame;
  s.recheck_frame = t->recheck_frame;
  s.key = {t->address, t->guest_format, t->guest_width, t->guest_height, t->slices, t->cube, t->shadow};
  return s;
}

nxr::ResolvedTexture* found(const Key& k) {
  return g_resolved->Find(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
}
}  // namespace

void reset(float scale_x, float scale_y) {
  if (g_resolved) g_resolved->Watch(nullptr);
  g_resolved = std::make_unique<nxr::ResolvedTextures>();
  g_resolved->Initialize(&g_device, nxr::RenderScale{scale_x, scale_y});
}

void set_shadow_scale(float scale_x, float scale_y) { g_resolved->SetShadowScale(nxr::RenderScale{scale_x, scale_y}); }

void watch(const uint8_t* memory, uint64_t size, Allocated allocated) {
  fake_memory::g_test.data = memory;
  fake_memory::g_test.size = size;
  fake_memory::g_test.allocated = allocated;
  g_resolved->Watch(memory ? &g_memory : nullptr);
}

void event(uint32_t start, uint32_t length, bool exact) {
  if (fake_memory::g_test.callback) fake_memory::g_test.callback(fake_memory::g_test.context, start, length, exact);
}

State get_or_create(const Key& k) {
  return state_of(g_resolved->GetOrCreate(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow));
}
State find(const Key& k) { return state_of(found(k)); }
State find_newest(uint32_t address, int cube) {
  return state_of(cube == 2 ? g_resolved->FindNewest(address) : g_resolved->FindNewest(address, cube == 1));
}
bool touch(const Key& k, uint32_t guest_bytes) {
  nxr::ResolvedTexture* t = found(k);
  if (t) g_resolved->Touch(t, guest_bytes);
  return t != nullptr;
}
bool mark_used(const Key& k) {
  nxr::ResolvedTexture* t = found(k);
  if (t) g_resolved->MarkUsed(t);
  return t != nullptr;
}
bool packed_view(const Key& k, uint32_t slice) {
  nxr::ResolvedTexture* t = found(k);
  if (!t) return false;
  t->read_packed = true;
  return t->PackedSliceView(&g_device, slice) != nullptr;
}
bool slice_view(const Key& k, uint32_t slice) {
  nxr::ResolvedTexture* t = found(k);
  return t && t->SliceView(slice) != nullptr;
}
State vertex_source(uint32_t begin, uint32_t size) { return state_of(g_resolved->VertexSource(begin, size)); }
void end_frame(uint64_t unused_frames, uint64_t keep_bytes, uint32_t& count, uint64_t& bytes) {
  const nxr::Freed freed = g_resolved->EndFrame(unused_frames, keep_bytes);
  count = freed.count;
  bytes = freed.bytes;
}
uint64_t generation() { return g_resolved->generation(); }
uint64_t bytes() { return g_resolved->bytes(); }
uint64_t count() { return g_resolved->count(); }
uint64_t frame() { return g_resolved->frame(); }

uint32_t guest_bytes(uint32_t fetch0, uint32_t fetch5, uint32_t format, uint32_t width, uint32_t height,
                     uint32_t slices, bool cube) {
  return nxr::ResolveGuestBytes(fetch0, fetch5, format, width, height, slices, cube);
}
bool resolvable(uint32_t format) { return nxr::ResolvableFormat(format); }

}  // namespace ref_resolved
