// NativeXRenderer's code of the present (task T-0210's test), built with stand ins of what it calls. run.py takes the
// code from local/reborn into the build folder (the nxr_*.inc files, never committed); this file gives it DiligentCore's
// types as small records: every draw, dispatch, copy, clear and upload it makes goes into nxr_ref::Recording, which the
// test runs on the GPU with NativeXRenderer's own shaders. The stand ins are ours; the logic is NativeXRenderer's.
#include "nxr_record.h"

#include <algorithm>
#include <array>
#include <new>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <string>
#include <vector>

#include "NIS_Config.h"

// Dear ImGui of the SDK (header only here; its few functions that are not inline are test_present.cpp's). Its asserts
// are off, as in a release build.
#define IM_ASSERT(_EXPR) ((void)0)
#include <imgui.h>

#define REXLOG_INFO(...) ((void)0)
#define REXLOG_WARN(...) ((void)0)
#define REXLOG_ERROR(...) ((void)0)

namespace fmt {
template <class... A>
std::string format(const char*, A&&...) {
  return std::string();
}
}  // namespace fmt

namespace {
nxr_ref::Recording g_record;
}

// ---- DiligentCore, as far as the present's code uses it ----
namespace Diligent {

enum TEXTURE_FORMAT { TEX_FORMAT_UNKNOWN, TEX_FORMAT_RGBA16_FLOAT, TEX_FORMAT_R32_UINT, TEX_FORMAT_RGBA8_UNORM,
                      TEX_FORMAT_RGBA32_FLOAT };
enum RESOURCE_DIMENSION { RESOURCE_DIM_TEX_2D };
enum USAGE { USAGE_DEFAULT, USAGE_IMMUTABLE, USAGE_DYNAMIC };
enum BIND_FLAGS : uint32_t { BIND_NONE = 0, BIND_VERTEX_BUFFER = 1, BIND_INDEX_BUFFER = 2, BIND_UNIFORM_BUFFER = 4,
                             BIND_SHADER_RESOURCE = 8, BIND_RENDER_TARGET = 32, BIND_UNORDERED_ACCESS = 128 };
inline BIND_FLAGS operator|(BIND_FLAGS a, BIND_FLAGS b) { return BIND_FLAGS(uint32_t(a) | uint32_t(b)); }
enum CPU_ACCESS_FLAGS { CPU_ACCESS_NONE, CPU_ACCESS_WRITE };
enum MAP_TYPE { MAP_WRITE };
enum MAP_FLAGS { MAP_FLAG_DISCARD };
enum RESOURCE_STATE_TRANSITION_MODE { RESOURCE_STATE_TRANSITION_MODE_NONE, RESOURCE_STATE_TRANSITION_MODE_TRANSITION };
enum TEXTURE_VIEW_TYPE { TEXTURE_VIEW_SHADER_RESOURCE, TEXTURE_VIEW_RENDER_TARGET, TEXTURE_VIEW_UNORDERED_ACCESS };
enum SHADER_TYPE { SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL, SHADER_TYPE_COMPUTE };
enum VALUE_TYPE { VT_UINT16, VT_UINT32 };
enum SET_VERTEX_BUFFERS_FLAGS { SET_VERTEX_BUFFERS_FLAG_RESET };

struct TextureDesc {
  const char* Name = nullptr;
  RESOURCE_DIMENSION Type = RESOURCE_DIM_TEX_2D;
  uint32_t Width = 0, Height = 0;
  TEXTURE_FORMAT Format = TEX_FORMAT_UNKNOWN;
  USAGE Usage = USAGE_DEFAULT;
  uint32_t BindFlags = 0;
};
struct TextureViewDesc {
  TEXTURE_FORMAT Format = TEX_FORMAT_UNKNOWN;
};
struct BufferDesc {
  const char* Name = nullptr;
  uint64_t Size = 0;
  USAGE Usage = USAGE_DEFAULT;
  uint32_t BindFlags = 0;
  uint32_t CPUAccessFlags = 0;
};
struct Box {
  uint32_t MinX = 0, MaxX = 0, MinY = 0, MaxY = 0;
};
struct TextureSubResData {
  const void* pData = nullptr;
  uint64_t Stride = 0;
};
struct TextureData {
  TextureSubResData* pSubResources = nullptr;
  uint32_t NumSubresources = 0;
};
struct Viewport {
  float TopLeftX = 0, TopLeftY = 0, Width = 0, Height = 0, MinDepth = 0, MaxDepth = 1;
};
struct Rect {
  int32_t left = 0, top = 0, right = 0, bottom = 0;
};
struct DrawAttribs {
  uint32_t NumVertices = 0;
};
struct DrawIndexedAttribs {
  uint32_t NumIndices = 0;
  VALUE_TYPE IndexType = VT_UINT16;
  uint32_t FirstIndexLocation = 0;
  uint32_t BaseVertex = 0;
};
struct DispatchComputeAttribs {
  DispatchComputeAttribs(uint32_t x, uint32_t y, uint32_t z) : X(x), Y(y), Z(z) {}
  uint32_t X, Y, Z;
};

struct IDeviceObject {
  virtual ~IDeviceObject() = default;
  int refs = 1;
  void AddRef() { ++refs; }
  void Release() {
    if (--refs == 0) delete this;
  }
};
struct ITexture;
struct ITextureView : IDeviceObject {
  ITexture* texture = nullptr;
  TextureViewDesc desc;
  TEXTURE_VIEW_TYPE type = TEXTURE_VIEW_SHADER_RESOURCE;
  const TextureViewDesc& GetDesc() const { return desc; }
  ITexture* GetTexture() const { return texture; }
};
struct ITexture : IDeviceObject {
  int id = -1;  // in the record
  TextureDesc desc;
  ITextureView views[3];
  ITexture() {
    for (int i = 0; i < 3; ++i) {
      views[i].texture = this;
      views[i].type = TEXTURE_VIEW_TYPE(i);
      views[i].refs = 1 << 20;  // owned by the texture
    }
  }
  const TextureDesc& GetDesc() const { return desc; }
  ITextureView* GetDefaultView(TEXTURE_VIEW_TYPE type) { return &views[type]; }
};
struct IBuffer : IDeviceObject {
  std::vector<uint8_t> bytes;
};
struct IShaderResourceVariable {
  IDeviceObject* object = nullptr;
  void Set(IDeviceObject* o) { object = o; }
};
struct IShaderResourceBinding : IDeviceObject {
  std::map<std::string, IShaderResourceVariable> variables;
  IShaderResourceVariable* GetVariableByName(SHADER_TYPE, const char* name) { return &variables[name]; }
};
struct IPipelineState : IDeviceObject {
  int kind = 0;  // 0 to 2 the scaling's pixel passes, 3 NVScaler, 4 NVSharpen, 5 the overlay
  IBuffer* constants = nullptr;
  void CreateShaderResourceBinding(IShaderResourceBinding** out, bool) { *out = new IShaderResourceBinding; }
};

template <class T>
class RefCntAutoPtr {
 public:
  RefCntAutoPtr() = default;
  RefCntAutoPtr(const RefCntAutoPtr& o) : p_(o.p_) {
    if (p_) p_->AddRef();
  }
  RefCntAutoPtr& operator=(const RefCntAutoPtr& o) {
    if (o.p_) o.p_->AddRef();
    Release();
    p_ = o.p_;
    return *this;
  }
  ~RefCntAutoPtr() { Release(); }
  void Release() {
    if (p_) p_->Release();
    p_ = nullptr;
  }
  T** operator&() {
    Release();
    return &p_;
  }
  T* operator->() const { return p_; }
  operator T*() const { return p_; }
  T* RawPtr() const { return p_; }
  explicit operator bool() const { return p_ != nullptr; }

 private:
  T* p_ = nullptr;
};

nxr_ref::Format format_of(TEXTURE_FORMAT f) {
  switch (f) {
    case TEX_FORMAT_RGBA16_FLOAT: return nxr_ref::Format::kRgba16f;
    case TEX_FORMAT_R32_UINT: return nxr_ref::Format::kR32ui;
    case TEX_FORMAT_RGBA8_UNORM: return nxr_ref::Format::kRgba8;
    case TEX_FORMAT_RGBA32_FLOAT: return nxr_ref::Format::kRgba32f;
    default: return nxr_ref::Format::kOther;
  }
}
uint32_t bytes_of(TEXTURE_FORMAT f) {
  switch (f) {
    case TEX_FORMAT_RGBA16_FLOAT: return 8;
    case TEX_FORMAT_RGBA32_FLOAT: return 16;
    default: return 4;
  }
}

struct IRenderDevice {
  void CreateTexture(const TextureDesc& desc, const TextureData* data, ITexture** out) {
    auto* t = new ITexture;
    t->desc = desc;
    for (auto& v : t->views) v.desc.Format = desc.Format;
    nxr_ref::Texture record;
    record.width = desc.Width;
    record.height = desc.Height;
    record.format = format_of(desc.Format);
    if (data && data->pSubResources) {
      const uint32_t row = desc.Width * bytes_of(desc.Format);
      const auto* src = static_cast<const uint8_t*>(data->pSubResources[0].pData);
      for (uint32_t y = 0; y < desc.Height; ++y) {
        record.init.insert(record.init.end(), src + y * data->pSubResources[0].Stride,
                           src + y * data->pSubResources[0].Stride + row);
      }
    }
    t->id = int(g_record.textures.size());
    g_record.textures.push_back(record);
    nxr_ref::Op op;
    op.kind = nxr_ref::OpKind::kCreate;
    op.texture = t->id;
    g_record.ops.push_back(op);
    *out = t;
  }
  void IdleGPU() {}
  void CreateBuffer(const BufferDesc& desc, const void*, IBuffer** out) {
    auto* b = new IBuffer;
    b->bytes.assign(desc.Size, 0);
    *out = b;
  }
};

struct SwapChainDesc {
  uint32_t Width = 0, Height = 0;
};

struct IDeviceContext {
  ITextureView* target = nullptr;
  Viewport viewport;
  Rect scissor;
  IPipelineState* pipeline = nullptr;
  IShaderResourceBinding* resources = nullptr;
  IBuffer* vertex_buffer = nullptr;
  IBuffer* index_buffer = nullptr;
  int vertex_snapshot = -1, index_snapshot = -1;

  void Flush() {}
  void WaitForIdle() {}
  void MapBuffer(IBuffer* buffer, MAP_TYPE, MAP_FLAGS, void*& data) { data = buffer->bytes.data(); }
  void UnmapBuffer(IBuffer*, MAP_TYPE) {
    vertex_snapshot = index_snapshot = -1;  // a new upload: snapshots again at the next draw
  }
  void SetRenderTargets(uint32_t count, ITextureView** views, ITextureView*, RESOURCE_STATE_TRANSITION_MODE) {
    target = count ? views[0] : nullptr;
  }
  void ClearRenderTarget(ITextureView* view, const float* rgba, RESOURCE_STATE_TRANSITION_MODE) {
    nxr_ref::Op op;
    op.kind = nxr_ref::OpKind::kClear;
    op.texture = view->texture->id;
    std::memcpy(op.color, rgba, sizeof(op.color));
    g_record.ops.push_back(op);
  }
  void SetViewports(uint32_t, const Viewport* v, uint32_t, uint32_t) { viewport = *v; }
  void SetScissorRects(uint32_t, const Rect* r, uint32_t, uint32_t) { scissor = *r; }
  void SetPipelineState(IPipelineState* p) { pipeline = p; }
  void CommitShaderResources(IShaderResourceBinding* srb, RESOURCE_STATE_TRANSITION_MODE) { resources = srb; }
  void UpdateTexture(ITexture* texture, uint32_t, uint32_t, const Box& box, const TextureSubResData& data,
                     RESOURCE_STATE_TRANSITION_MODE, RESOURCE_STATE_TRANSITION_MODE) {
    nxr_ref::Op op;
    op.kind = nxr_ref::OpKind::kUpdate;
    op.texture = texture->id;
    const uint32_t row = (box.MaxX - box.MinX) * bytes_of(texture->desc.Format);
    const auto* src = static_cast<const uint8_t*>(data.pData);
    for (uint32_t y = box.MinY; y < box.MaxY; ++y) {
      op.data.insert(op.data.end(), src + (y - box.MinY) * data.Stride, src + (y - box.MinY) * data.Stride + row);
    }
    g_record.ops.push_back(op);
  }
  void SetVertexBuffers(uint32_t, uint32_t, IBuffer** buffers, const uint64_t*, RESOURCE_STATE_TRANSITION_MODE,
                        SET_VERTEX_BUFFERS_FLAGS) {
    vertex_buffer = buffers[0];
    vertex_snapshot = -1;
  }
  void SetIndexBuffer(IBuffer* buffer, uint64_t, RESOURCE_STATE_TRANSITION_MODE) {
    index_buffer = buffer;
    index_snapshot = -1;
  }
  int source_of(const char* name) {
    if (!resources) return -1;
    auto found = resources->variables.find(name);
    if (found == resources->variables.end() || !found->second.object) return -1;
    return static_cast<ITextureView*>(found->second.object)->texture->id;
  }
  nxr_ref::Rect viewport_rect() const {
    return {int32_t(viewport.TopLeftX), int32_t(viewport.TopLeftY), uint32_t(viewport.Width),
            uint32_t(viewport.Height)};
  }
  void Draw(const DrawAttribs&) {
    nxr_ref::Op op;
    op.kind = nxr_ref::OpKind::kDraw;
    op.pass = nxr_ref::DrawPass(pipeline->kind);
    op.texture = target->texture->id;
    op.source = source_of("source");
    op.viewport = viewport_rect();
    op.scissor[0] = scissor.left, op.scissor[1] = scissor.top, op.scissor[2] = scissor.right,
    op.scissor[3] = scissor.bottom;
    op.data = pipeline->constants->bytes;
    g_record.ops.push_back(op);
  }
  void DispatchCompute(const DispatchComputeAttribs& groups) {
    nxr_ref::Op op;
    op.kind = nxr_ref::OpKind::kDispatch;
    op.scaler = pipeline->kind == 3;
    op.source = source_of("in_texture");
    op.texture = source_of("out_texture");
    op.groups[0] = groups.X;
    op.groups[1] = groups.Y;
    op.data = pipeline->constants->bytes;
    g_record.ops.push_back(op);
  }
  void DrawIndexed(const DrawIndexedAttribs& attribs) {
    if (vertex_snapshot < 0) {
      vertex_snapshot = int(g_record.buffers.size());
      g_record.buffers.push_back(vertex_buffer->bytes);
    }
    if (index_snapshot < 0) {
      index_snapshot = int(g_record.buffers.size());
      g_record.buffers.push_back(index_buffer->bytes);
    }
    nxr_ref::Op op;
    op.kind = nxr_ref::OpKind::kOverlay;
    op.texture = target->texture->id;
    op.source = source_of("overlay_texture");
    op.viewport = viewport_rect();
    op.scissor[0] = scissor.left, op.scissor[1] = scissor.top, op.scissor[2] = scissor.right,
    op.scissor[3] = scissor.bottom;
    op.data = pipeline->constants->bytes;
    op.vertices = vertex_snapshot;
    op.indices = index_snapshot;
    op.first_index = attribs.FirstIndexLocation;
    op.index_count = attribs.NumIndices;
    op.base_vertex = int32_t(attribs.BaseVertex);
    g_record.ops.push_back(op);
  }
};

}  // namespace Diligent

// ---- ReXGlue, as far as it is used ----
namespace rex {
namespace system {
struct GammaRamp {
  uint32_t table[256];
  uint32_t pwl[128][3];
  uint64_t version;
};
struct IGraphicsSystem {
  GammaRamp ramp{};
  bool GetGammaRamp(GammaRamp& out) {
    out = ramp;
    return true;
  }
};
}  // namespace system
namespace graphics::xenos {
enum class TextureFormat : uint32_t { k_8_8_8_8 = 6, k_2_10_10_10 = 7, k_2_10_10_10_AS_16_16_16_16 = 54 };
}
// rex/overlay_renderer.h and the UI system's DrawOverlays (rex/ui/ui_system.h), as far as the overlay uses them.
class IOverlayRenderer {
 public:
  virtual ~IOverlayRenderer() = default;
  virtual void RenderOverlays(ImDrawData& draw_data) = 0;
};
namespace ui {
struct Window;
struct IUISystem {
  ImDrawData* frame = nullptr;  // the overlay frame of the next DrawOverlays, none: no dialog open
  void DrawOverlays(IOverlayRenderer& renderer) {
    if (frame) renderer.RenderOverlays(*frame);
  }
};
namespace compat {
IUISystem* g_ui = nullptr;
IUISystem* GetUI() { return g_ui; }
}  // namespace compat
}  // namespace ui
}  // namespace rex

// NativeXRenderer's scale.h (its own namespace).
#include "nxr_scale.h"

// ---- NativeXRenderer, as far as the present's code uses it ----
namespace native_x_renderer {
using namespace Diligent;
namespace xenos = rex::graphics::xenos;

struct BlitRect {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
};

struct BlitOptions {
  bool swap_red_blue = false;
  float scale = 1.0f;
  uint32_t swizzle = 0 | 1 << 3 | 2 << 6 | 3 << 9;
  Diligent::ITextureView* ramp = nullptr;
  bool gamma_pwl = false;
};

class Blitter {
 public:
  using Rect = BlitRect;
  using Options = BlitOptions;
  enum class Source { kColor, kColorScaled, kColorGamma };
  void Copy(IDeviceContext*, ITextureView* source, Source kind, const Rect& from, ITextureView* target, const Rect& to,
            const Options& options = {}) {
    if (!source || !target || !to.width || !to.height) return;
    if (kind == Source::kColorGamma && !options.ramp) return;
    nxr_ref::Op op;
    op.kind = nxr_ref::OpKind::kBlit;
    op.blit = kind == Source::kColor ? nxr_ref::BlitKind::kColor
              : kind == Source::kColorScaled ? nxr_ref::BlitKind::kColorScaled
                                             : nxr_ref::BlitKind::kColorGamma;
    op.source = source->texture->id;
    op.ramp = options.ramp ? options.ramp->texture->id : -1;
    op.texture = target->texture->id;
    op.from = {from.x, from.y, from.width, from.height};
    op.to = {to.x, to.y, to.width, to.height};
    op.swizzle = options.swizzle;
    op.gamma_pwl = options.gamma_pwl;
    op.scale = options.scale;
    g_record.ops.push_back(op);
  }
};

// scaling.h's class with its members, the pipeline made by the stand in below.
class Scaling {
 public:
  enum class Filter { kBilinear, kFsr, kNis, kMetalFx };  // 0.4.8.7: kMetalFx is chosen only on macOS
  static const char* FilterName(Filter) { return ""; }
  bool Apply(IDeviceContext* context, Blitter& blit, ITextureView* source, uint32_t width, uint32_t height,
             ITextureView* target, const BlitRect& to);
  void InitializeValues(Filter filter, float sharpness);

  enum class Pass : uint8_t { kEasu, kRcas, kCas, kNisScaler, kNisSharpen };
  struct Pipeline {
    RefCntAutoPtr<IPipelineState> pso;
    RefCntAutoPtr<IShaderResourceBinding> srb;
  };
  struct Size {
    uint32_t width = 0, height = 0;
    bool operator==(const Size&) const = default;
  };
  Pipeline* GetPipeline(Pass pass, TEXTURE_FORMAT target_format);
  ITexture* Intermediate(uint32_t slot, Size size);
  void DrawPass(IDeviceContext* context, Pass pass, ITextureView* source, Size in, ITextureView* target,
                const BlitRect& to, float param);
  void DispatchNis(IDeviceContext* context, ITextureView* source, Size in, Size out, ITexture* target,
                   float sharpness);
  static std::vector<Size> Steps(Size in, Size out);

  IRenderDevice* device_ = nullptr;
  Filter filter_ = Filter::kBilinear;
  bool active_ = false;
  float rcas_stops_ = -1.0f;
  float nis_sharpness_ = 0.5f;
  float cas_sharpness_ = -1.0f;
  uint32_t nis_block_width_ = 32, nis_block_height_[2] = {24, 32}, nis_threads_ = 128;
  RefCntAutoPtr<IBuffer> constants_, nis_constants_;
  std::map<Pass, Pipeline> pipelines_;
  std::array<RefCntAutoPtr<ITexture>, 3> intermediates_;
  uint32_t applied_ = 0;
  bool logged_ = false;
  Size logged_in_, logged_out_;
};

Scaling::Pipeline* Scaling::GetPipeline(Pass pass, TEXTURE_FORMAT) {
  Pipeline& p = pipelines_[pass];
  if (!p.pso) {
    IPipelineState* state = new IPipelineState;
    state->kind = int(pass);
    state->constants = pass == Pass::kNisScaler || pass == Pass::kNisSharpen ? nis_constants_.RawPtr()
                                                                              : constants_.RawPtr();
    *(&p.pso) = state;
    IShaderResourceBinding* srb = nullptr;
    state->CreateShaderResourceBinding(&srb, true);
    *(&p.srb) = srb;
  }
  return &p;
}

void Scaling::InitializeValues(Filter filter, float sharpness) {
  filter_ = filter;
#include "nxr_sharpness.inc"
  device_->CreateBuffer({nullptr, 48}, nullptr, &constants_);
  device_->CreateBuffer({nullptr, sizeof(NISConfig)}, nullptr, &nis_constants_);
}

#include "nxr_scaling.inc"

class DisplayGamma {
 public:
  void Update(IDeviceContext* context);
  ITextureView* Apply(IDeviceContext* context, Blitter& blit, ITextureView* front, uint32_t width, uint32_t height,
                      uint32_t guest_format, uint32_t swizzle);
  IRenderDevice* device_ = nullptr;
  rex::system::IGraphicsSystem* graphics_ = nullptr;
  rex::system::GammaRamp ramp_{};
  std::optional<uint64_t> uploaded_version_;
  std::optional<uint32_t> logged_format_;
  RefCntAutoPtr<ITexture> ramp_texture_;
  RefCntAutoPtr<ITexture> target_;
};

#include "nxr_gamma.inc"

struct Device {
  IDeviceContext context_;
  SwapChainDesc swap_desc_;
  bool force_vsync_ = false;
  IDeviceContext* context() { return &context_; }
  // The pre game presenter's device (pregame.cpp): its window minimized or not, its swap chain's back buffer, the
  // frames presented.
  bool minimized_ = false;
  ITexture* back_ = nullptr;
  uint64_t presents_ = 0;
  bool UpdateSize() { return !minimized_; }
  ITextureView* BackBuffer() { return back_ ? back_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET) : nullptr; }
  double Present() {
    ++presents_;
    return 0.0;
  }
  IRenderDevice* device();
  struct SwapChain {
    SwapChainDesc* desc;
    const SwapChainDesc& GetDesc() const { return *desc; }
  } swap_chain_{&swap_desc_};
  SwapChain* swap_chain() { return &swap_chain_; }
  std::string WantedPresentMode() const;
};

IRenderDevice g_render_device;
IRenderDevice* Device::device() { return &g_render_device; }
Device* g_device = new Device;
DisplayGamma g_gamma;
Blitter g_blit;
Scaling g_scaling;
int32_t g_present_area[4] = {};

#include "nxr_compose.inc"

// The cvars the present's code reads.
struct Cvars {
  double native_x_renderer_aspect = 0.0;
  bool native_x_renderer_fill_screen = true;
  double native_x_renderer_resolution_scale = 0.0;
  double native_x_renderer_upscale_ratio = 0.0;
  std::string native_x_renderer_present_mode;
} g_cvars;
#define REXCVAR_GET(name) (g_cvars.name)

std::atomic<int> g_vsync{-1};
#include "nxr_present_modes.inc"

RenderScale g_scale;
double g_aspect_factor = 1.0;

struct Profile {
  uint32_t output_width = 1280, output_height = 720;
  bool widens_cameras = true;
};
struct AdapterInfo {
  struct {
    uint32_t MaxTexture2DDimension = 0;
  } Texture;
};
struct ScaleDevice {
  SwapChainDesc desc;
  AdapterInfo adapter;
  struct SC {
    SwapChainDesc* d;
    const SwapChainDesc& GetDesc() const { return *d; }
  } sc{&desc};
  struct RD {
    AdapterInfo* a;
    const AdapterInfo& GetAdapterInfo() const { return *a; }
  } rd{&adapter};
  SC* swap_chain() { return &sc; }
  RD* device() { return &rd; }
};

void choose_scale_block(ScaleDevice* device, const Profile& profile) {
#include "nxr_scale_block.inc"
}

// overlay.h's class with its members (0.4.8.7).
class Overlay final : public rex::IOverlayRenderer {
 public:
  void Present(IDeviceContext* context, ITextureView* target, uint32_t width, uint32_t height,
               rex::ui::Window* window);
  void RenderOverlays(ImDrawData& draw_data) override;
  void ReleaseTextures();

  struct TextureEntry {
    RefCntAutoPtr<ITexture> texture;
    RefCntAutoPtr<IShaderResourceBinding> srb;
  };
  bool Upload(ImTextureData& texture);
  void UpdateTextures(ImDrawData& draw_data);
  bool MakeWhite();

  IRenderDevice* device_ = nullptr;
  RefCntAutoPtr<IPipelineState> pipeline_;
  RefCntAutoPtr<IBuffer> constants_;
  RefCntAutoPtr<IBuffer> vertices_, indices_;
  uint32_t vertex_capacity_ = 0, index_capacity_ = 0;
  std::unordered_map<const ImTextureData*, std::unique_ptr<TextureEntry>> textures_;
  struct Retired {
    uint64_t frame;
    std::unique_ptr<TextureEntry> entry;
  };
  std::vector<Retired> retired_;
  uint64_t frame_ = 0;
  std::unique_ptr<TextureEntry> white_;
  IDeviceContext* context_ = nullptr;
  ITextureView* target_ = nullptr;
  uint32_t width_ = 0, height_ = 0;
};

namespace {
#include "nxr_overlay_reserve.inc"
}  // namespace
#include "nxr_overlay.inc"

std::unique_ptr<Overlay> g_overlay;

#include "nxr_pregame.inc"

}  // namespace native_x_renderer

// ---- nxr_record.h ----
namespace nxr_ref {
namespace nxr = native_x_renderer;

void reset() {
  // The overlay's textures stay: their images were made by the record before, which the test keeps.
  std::vector<Texture> kept = g_record.textures;
  g_record = Recording();
  g_record.textures = kept;
}
const Recording& recording() { return g_record; }

int external_texture(uint32_t width, uint32_t height, Format format) {
  Texture t;
  t.width = width;
  t.height = height;
  t.format = format;
  t.external = true;
  g_record.textures.push_back(t);
  return int(g_record.textures.size()) - 1;
}

namespace {
// A texture of DiligentCore's standing for an external one.
Diligent::ITexture* view_texture(int id, uint32_t width, uint32_t height) {
  static std::map<int, Diligent::ITexture*> made;
  Diligent::ITexture*& t = made[id];
  if (!t) {
    t = new Diligent::ITexture;
    t->id = id;
  }
  t->desc.Width = width;
  t->desc.Height = height;
  t->desc.Format = Diligent::TEX_FORMAT_RGBA8_UNORM;
  for (auto& v : t->views) v.desc.Format = t->desc.Format;
  return t;
}
}  // namespace

void init_scaling(int filter, float sharpness) {
  nxr::g_scaling.~Scaling();
  new (&nxr::g_scaling) nxr::Scaling();
  nxr::g_scaling.device_ = &nxr::g_render_device;
  nxr::g_scaling.InitializeValues(nxr::Scaling::Filter(filter), sharpness);
}

void scaling_values(float& rcas, float& nis, float& cas, bool& active) {
  rcas = nxr::g_scaling.rcas_stops_;
  nis = nxr::g_scaling.nis_sharpness_;
  cas = nxr::g_scaling.cas_sharpness_;
  active = nxr::g_scaling.active_;
}

namespace {
rex::system::IGraphicsSystem g_graphics;
}

void init_gamma(bool reported) {
  nxr::g_gamma.~DisplayGamma();
  new (&nxr::g_gamma) nxr::DisplayGamma();
  nxr::g_gamma.device_ = &nxr::g_render_device;
  if (!reported) return;
  // DisplayGamma::Initialize: the ramp as reported then, and the ramp texture.
  nxr::g_gamma.graphics_ = &g_graphics;
  g_graphics.GetGammaRamp(nxr::g_gamma.ramp_);
  Diligent::TextureDesc desc;
  desc.Width = 256;
  desc.Height = 4;
  desc.Format = Diligent::TEX_FORMAT_R32_UINT;
  nxr::g_render_device.CreateTexture(desc, nullptr, &nxr::g_gamma.ramp_texture_);
}

void set_ramp(const uint32_t (&table)[256], const uint32_t (&pwl)[128][3], uint64_t version) {
  std::memcpy(g_graphics.ramp.table, table, sizeof(table));
  std::memcpy(g_graphics.ramp.pwl, pwl, sizeof(pwl));
  g_graphics.ramp.version = version;
}

void compose(int front, uint32_t front_width, uint32_t front_height, uint32_t guest_format, uint32_t swizzle,
             int target, uint32_t width, uint32_t height) {
  nxr::g_device->swap_desc_ = {width, height};
  // PresentFrontBuffer: the whole window until ComposePicture places the picture.
  nxr::g_present_area[0] = nxr::g_present_area[1] = 0;
  nxr::g_present_area[2] = int32_t(width);
  nxr::g_present_area[3] = int32_t(height);
  Diligent::ITexture* t = view_texture(target, width, height);
  Diligent::ITextureView* srv = nullptr;
  if (front >= 0) srv = view_texture(front, front_width, front_height)->GetDefaultView(Diligent::TEXTURE_VIEW_SHADER_RESOURCE);
  nxr::ComposePicture(srv, srv ? front_width : 0, srv ? front_height : 0, guest_format, swizzle,
                      t->GetDefaultView(Diligent::TEXTURE_VIEW_RENDER_TARGET));
}

void present_area(int32_t (&out)[4]) { std::memcpy(out, nxr::g_present_area, sizeof(out)); }

std::vector<std::pair<uint32_t, uint32_t>> steps(uint32_t in_w, uint32_t in_h, uint32_t out_w, uint32_t out_h) {
  std::vector<std::pair<uint32_t, uint32_t>> out;
  for (const auto& s : nxr::Scaling::Steps({in_w, in_h}, {out_w, out_h})) out.push_back({s.width, s.height});
  return out;
}

// Overlay::Initialize as far as the record needs it: the device and the pipeline with its constants.
void setup_overlay(nxr::Overlay& overlay) {
  overlay.device_ = &nxr::g_render_device;
  auto* state = new Diligent::IPipelineState;
  state->kind = 5;
  nxr::g_render_device.CreateBuffer({nullptr, 16}, nullptr, &overlay.constants_);
  state->constants = overlay.constants_.RawPtr();
  *(&overlay.pipeline_) = state;
}

void init_overlay() {
  nxr::g_overlay = std::make_unique<nxr::Overlay>();
  setup_overlay(*nxr::g_overlay);
}

void pregame_start(int target, uint32_t width, uint32_t height) {
  auto pre_game = std::make_unique<nxr::PreGame>();
  pre_game->device = std::make_unique<nxr::Device>();
  pre_game->device->swap_desc_ = {width, height};
  pre_game->device->back_ = view_texture(target, width, height);
  setup_overlay(pre_game->overlay);
  nxr::g_pre_game = std::move(pre_game);
}

void pregame_frame(bool minimized, ImDrawData* frame) {
  rex::ui::IUISystem ui;
  ui.frame = frame;
  rex::ui::compat::g_ui = &ui;
  nxr::g_pre_game->device->minimized_ = minimized;
  nxr::PresentPreGameFrame();
  rex::ui::compat::g_ui = nullptr;
}

uint64_t pregame_stop() {
  const uint64_t frames = nxr::g_pre_game ? nxr::g_pre_game->frames : 0;
  nxr::StopPreGamePresenter();
  return frames;
}

void overlay_present(int target, uint32_t width, uint32_t height, ImDrawData* frame) {
  rex::ui::IUISystem ui;
  ui.frame = frame;
  rex::ui::compat::g_ui = &ui;
  Diligent::ITexture* t = view_texture(target, width, height);
  nxr::g_overlay->Present(nxr::g_device->context(), t->GetDefaultView(Diligent::TEXTURE_VIEW_RENDER_TARGET), width,
                          height, nullptr);
  rex::ui::compat::g_ui = nullptr;
}

void overlay_release() { nxr::g_overlay->ReleaseTextures(); }

ScaleOut choose_scale(const ScaleIn& in) {
  nxr::g_cvars.native_x_renderer_aspect = in.aspect;
  nxr::g_cvars.native_x_renderer_fill_screen = in.fill_screen;
  nxr::g_cvars.native_x_renderer_resolution_scale = in.resolution_scale;
  nxr::g_cvars.native_x_renderer_upscale_ratio = in.upscale_ratio;
  nxr::ScaleDevice device;
  device.desc = {in.output_width, in.output_height};
  device.adapter.Texture.MaxTexture2DDimension = in.max_texture_2d;
  nxr::Profile profile;
  profile.output_width = in.guest_width;
  profile.output_height = in.guest_height;
  profile.widens_cameras = in.widens_cameras;
  nxr::choose_scale_block(&device, profile);
  return {nxr::g_scale.x, nxr::g_scale.y, nxr::g_aspect_factor};
}

std::vector<VkPresentModeKHR> present_modes_for(const std::string& mode, bool vsync_mailbox) {
  return nxr::PresentModesFor(mode, vsync_mailbox);
}

std::string wanted_present_mode(int vsync, bool force_vsync, const std::string& cvar) {
  nxr::g_vsync.store(vsync);
  nxr::g_cvars.native_x_renderer_present_mode = cvar;
  nxr::Device device;
  device.force_vsync_ = force_vsync;
  return device.WantedPresentMode();
}

bool nis_scaler(uint8_t (&config)[112], float sharpness, uint32_t in_w, uint32_t in_h, uint32_t tex_w, uint32_t tex_h,
                uint32_t out_w, uint32_t out_h) {
  NISConfig c{};
  const bool ok = NVScalerUpdateConfig(c, sharpness, 0, 0, in_w, in_h, tex_w, tex_h, 0, 0, out_w, out_h, out_w, out_h,
                                       NISHDRMode::None);
  std::memcpy(config, &c, 112);
  return ok;
}

bool nis_sharpen(uint8_t (&config)[112], float sharpness, uint32_t in_w, uint32_t in_h, uint32_t tex_w,
                 uint32_t tex_h) {
  NISConfig c{};
  const bool ok = NVSharpenUpdateConfig(c, sharpness, 0, 0, in_w, in_h, tex_w, tex_h, 0, 0, NISHDRMode::None);
  std::memcpy(config, &c, 112);
  return ok;
}

const float* nis_coef_scale() { return &coef_scale[0][0]; }
const float* nis_coef_usm() { return &coef_usm[0][0]; }

void nis_optimizer(int arch, bool scaler, uint32_t& width, uint32_t& height, uint32_t& threads) {
  NISOptimizer o(scaler, NISGPUArchitecture(arch));
  width = o.GetOptimalBlockWidth();
  height = o.GetOptimalBlockHeight();
  threads = o.GetOptimalThreadGroupSize();
}

}  // namespace nxr_ref
