// The reference side of the test of the texture views (task T-0041). Built only by run.py. It is
// nxr_resolved_textures.cc (NativeXRenderer's own ResolvedTextures and its stand ins, included whole) with
// NativeXRenderer's own Textures look ups, from files run.py takes from local/reborn into the ignored build folder
// (never committed):
//   nxr_textures_class.inc         the class Textures (textures.h). The one change made to the text: its private
//                                  members are public, so that the test can name the placeholders it compares with.
//   nxr_textures_impl.inc          from textures.cpp: CreatePlaceholder, ReadsPackedWords, MayReadResolve,
//                                  Textures::Initialize, Sync, Count, View, FindView, IsResolved, Resolved,
//                                  HostSwizzle, FindSwizzle and ReadsPacked, as they are
//   sdk_guest_to_host_swizzle.inc  the SDK's TextureCache::GuestToHostSwizzle (cache.cpp)
// SwizzleSigns is the SDK's texture_util.cpp, linked.
//
// Written here from reading: the GuestTextures that Textures calls (guest_textures.h): its generations, of the frame
// and of each fetch constant's binding (UpdateTextureBindingsImpl), and GetView, GetActiveTextureHostSwizzle and
// GetActiveTextureSwizzledSigns, which ask the test. DiligentCore's ISampler, only named.
// A .cc file and not a .cpp, because the compile check cannot reach that folder.
#include "nxr_resolved_textures.cc"

#include <array>
#include <bit>
#include <memory>
#include <unordered_map>

#include <rex/graphics/pipeline/shader/spirv.h>
#include <rex/graphics/pipeline/texture/cache.h>

#include "reference_texture_views.h"

namespace rex::graphics {
#include "sdk_guest_to_host_swizzle.inc"
}  // namespace rex::graphics

namespace Diligent {
struct ISampler {};
}  // namespace Diligent

namespace native_x_renderer {

class GuestTextures {
 public:
  uint64_t generation() const { return generation_; }
  uint64_t generation(uint32_t fetch_constant) const { return generation_ + bindings_changed_[fetch_constant]; }
  Diligent::ITextureView* GetView(uint32_t fetch_constant, rex::graphics::xenos::FetchOpDimension dimension,
                                  bool is_signed, bool& other_dimension) {
    other_dimension = false;
    const uint64_t view = guest.view(guest.context, fetch_constant, uint32_t(dimension), is_signed, &other_dimension);
    return reinterpret_cast<Diligent::ITextureView*>(uintptr_t(view));
  }
  uint32_t GetActiveTextureHostSwizzle(uint32_t fetch_constant) const {
    return guest.host_swizzle(guest.context, fetch_constant);
  }
  uint8_t GetActiveTextureSwizzledSigns(uint32_t fetch_constant) const {
    return guest.signs(guest.context, fetch_constant);
  }

  ref_views::Guest guest;
  uint64_t generation_ = 1;
  std::array<uint64_t, 32> bindings_changed_{};
};

namespace texture_util = rex::graphics::texture_util;
#include "nxr_textures_class.inc"
#include "nxr_textures_impl.inc"

}  // namespace native_x_renderer

namespace ref_views {
namespace {
namespace nxr = native_x_renderer;
nxr::GuestTextures g_guest;
std::unique_ptr<nxr::Textures> g_textures;

rex::graphics::xenos::xe_gpu_texture_fetch_t fetch_of(const uint32_t words[6]) {
  rex::graphics::xenos::xe_gpu_texture_fetch_t f;
  static_assert(sizeof(f) == 24, "six words");
  std::memcpy(&f, words, sizeof(f));
  return f;
}

nxr::ResolvedTexture* found(const ref_resolved::Key& k) {
  return ref_resolved::g_resolved->Find(k.address, k.format, k.width, k.height, k.slices, k.cube, k.shadow);
}
}  // namespace

void init(const Guest& guest) {
  g_guest = nxr::GuestTextures();
  g_guest.guest = guest;
  g_textures = std::make_unique<nxr::Textures>();
  g_textures->Initialize(&ref_resolved::g_device, *ref_resolved::g_resolved, g_guest);
}

void guest_changed(uint32_t mask) {
  for (; mask; mask &= mask - 1) ++g_guest.bindings_changed_[std::countr_zero(mask)];
}

void begin_frame() {
  ++g_guest.generation_;
  g_textures->BeginFrame();
}

View view(uint32_t fetch_constant, const uint32_t words[6], uint32_t dimension, bool is_signed) {
  g_textures->TakeStats();
  View v;
  v.view = uintptr_t(g_textures->View(fetch_constant, fetch_of(words),
                                      rex::graphics::xenos::FetchOpDimension(dimension), is_signed));
  const nxr::Textures::Stats s = g_textures->TakeStats();
  v.kind = s.resolved ? 0 : s.guest ? 1 : s.placeholders ? 2 : s.other_dimension ? 3 : 9;
  if (s.resolved + s.guest + s.placeholders + s.other_dimension != 1) v.kind = 9;
  return v;
}

void host_swizzle(uint32_t fetch_constant, const uint32_t words[6], uint32_t& swizzle, uint8_t& signs) {
  g_textures->HostSwizzle(fetch_constant, fetch_of(words), swizzle, signs);
}

bool is_resolved(uint32_t fetch_constant, const uint32_t words[6]) {
  return g_textures->IsResolved(fetch_constant, fetch_of(words));
}

bool resolved(const uint32_t words[6], ref_resolved::Key& key) {
  const nxr::ResolvedTexture* t = g_textures->Resolved(fetch_of(words));
  if (!t) return false;
  key = {t->address, t->guest_format, t->guest_width, t->guest_height, t->slices, t->cube, t->shadow};
  return true;
}

bool reads_packed(uint32_t fetch_constant, const uint32_t words[6]) {
  return g_textures->ReadsPacked(fetch_constant, fetch_of(words));
}

uint32_t take_packed_read() { return g_textures->TakePackedRead(); }

uint64_t texture_view(const ref_resolved::Key& key) {
  nxr::ResolvedTexture* t = found(key);
  if (!t) return 0;
  return uintptr_t(t->cube ? t->CubeView() : t->ArrayView());
}

uint64_t packed_view(const ref_resolved::Key& key) {
  nxr::ResolvedTexture* t = found(key);
  return t ? uintptr_t(t->PackedArrayView()) : 0;
}

uint64_t placeholder(uint32_t which) {
  if (which < 3) return uintptr_t(g_textures->placeholder_views_[which]);
  return uintptr_t(g_textures->placeholder_packed_->GetDefaultView(Diligent::TEXTURE_VIEW_SHADER_RESOURCE));
}

bool read_packed(const ref_resolved::Key& key) {
  nxr::ResolvedTexture* t = found(key);
  return t && t->read_packed;
}

bool write_packed(const ref_resolved::Key& key, uint32_t slice) {
  nxr::ResolvedTexture* t = found(key);
  if (!t || !t->read_packed || t->cube) return false;
  if (!t->PackedSliceView(&ref_resolved::g_device, slice)) return false;
  t->packed_written = true;
  return true;
}

}  // namespace ref_views
