// A small GPU layer of our own for the sky, the weather and the night (docs/r2d/sky.md): textures and their views,
// buffers, programs bound by name, full screen draws, dispatches, copies, mips, readbacks and timers on the backend
// core (port/renderer/backend).
//
// The passes of the sky and the weather are ported from code written for DiligentCore's interface. So that they, and
// the next version of them, port line by line, this layer takes the shape of the part of that interface they use: the
// same names of structures, fields and calls. It is not DiligentCore: no line of it is here, and what is under the
// names is our own and does less.
//
// What it does its own way:
//   Barriers      every image and buffer keeps its layout, stages and access. A use adds a barrier only on a hazard, and
//                 all the barriers of a pass go out in one call. The transition modes of the calls are ignored.
//   Descriptors   a set is made once for each combination of bound things and kept, so a frame like the last one writes
//                 no descriptor. The uniform buffers' offsets are dynamic.
//   Dynamic data  a buffer of USAGE_DYNAMIC has pieces, one for each map in flight, taken again once the GPU passed them.
//   Readbacks     a staging texture or buffer has a ring of copies. A map for reading gives the newest copy the GPU has
//                 finished, or nothing. It never waits and never reads a copy in flight.
//   Lifetime      what is released is destroyed once the GPU passed the submit it could last have been used in.
//   Pipelines     can be made ahead of the frame that needs them, and the driver's results are kept for the next run
//                 (gfx_ahead.cpp).
//
// Threads: an IRenderDevice can be used from any thread (the programs are made on a worker). An IDeviceContext belongs
// to the thread that records.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../../backend/backend.h"
#include "../../../backend/pool.h"

#undef near  // (words of the Windows headers)
#undef far

namespace bf::render::gfx {

using Uint8 = std::uint8_t;
using Uint16 = std::uint16_t;
using Uint32 = std::uint32_t;
using Uint64 = std::uint64_t;
using Int32 = std::int32_t;
using Float32 = float;
using Bool = bool;
using Char = char;
using PVoid = void*;
inline constexpr Bool True = true;
inline constexpr Bool False = false;

// ---------------------------------------------------------------------------------------------------------------
// The kinds and flags. A format is Vulkan's own number, so an image of the draw path needs no table.

enum TEXTURE_FORMAT : uint32_t {
  TEX_FORMAT_UNKNOWN = VK_FORMAT_UNDEFINED,
  TEX_FORMAT_R8_UNORM = VK_FORMAT_R8_UNORM,
  TEX_FORMAT_RG8_UNORM = VK_FORMAT_R8G8_UNORM,
  TEX_FORMAT_RGBA8_UNORM = VK_FORMAT_R8G8B8A8_UNORM,
  TEX_FORMAT_RGBA8_UNORM_SRGB = VK_FORMAT_R8G8B8A8_SRGB,
  TEX_FORMAT_R16_SNORM = VK_FORMAT_R16_SNORM,
  TEX_FORMAT_R16_UNORM = VK_FORMAT_R16_UNORM,
  TEX_FORMAT_R16_FLOAT = VK_FORMAT_R16_SFLOAT,
  TEX_FORMAT_RG16_FLOAT = VK_FORMAT_R16G16_SFLOAT,
  TEX_FORMAT_RGBA16_FLOAT = VK_FORMAT_R16G16B16A16_SFLOAT,
  TEX_FORMAT_RGBA16_UNORM = VK_FORMAT_R16G16B16A16_UNORM,
  TEX_FORMAT_R32_FLOAT = VK_FORMAT_R32_SFLOAT,
  TEX_FORMAT_R32_UINT = VK_FORMAT_R32_UINT,
  TEX_FORMAT_RG32_FLOAT = VK_FORMAT_R32G32_SFLOAT,
  TEX_FORMAT_RGBA32_FLOAT = VK_FORMAT_R32G32B32A32_SFLOAT,
  TEX_FORMAT_RGBA32_UINT = VK_FORMAT_R32G32B32A32_UINT,
  TEX_FORMAT_R11G11B10_FLOAT = VK_FORMAT_B10G11R11_UFLOAT_PACK32,
  TEX_FORMAT_RGB10A2_UNORM = VK_FORMAT_A2B10G10R10_UNORM_PACK32,
  TEX_FORMAT_D32_FLOAT = VK_FORMAT_D32_SFLOAT,
  TEX_FORMAT_D16_UNORM = VK_FORMAT_D16_UNORM,
  TEX_FORMAT_D24_UNORM_S8_UINT = VK_FORMAT_D24_UNORM_S8_UINT,
  TEX_FORMAT_D32_FLOAT_S8X24_UINT = VK_FORMAT_D32_SFLOAT_S8_UINT,
};

enum RESOURCE_DIMENSION : uint8_t {
  RESOURCE_DIM_UNDEFINED = 0,
  RESOURCE_DIM_BUFFER,
  RESOURCE_DIM_TEX_2D,
  RESOURCE_DIM_TEX_2D_ARRAY,
  RESOURCE_DIM_TEX_3D,
  RESOURCE_DIM_TEX_CUBE,
};

enum BIND_FLAGS : uint32_t {
  BIND_NONE = 0,
  BIND_UNIFORM_BUFFER = 1,
  BIND_SHADER_RESOURCE = 2,
  BIND_RENDER_TARGET = 4,
  BIND_DEPTH_STENCIL = 8,
  BIND_UNORDERED_ACCESS = 16,
};
constexpr BIND_FLAGS operator|(BIND_FLAGS a, BIND_FLAGS b) { return BIND_FLAGS(uint32_t(a) | uint32_t(b)); }
constexpr BIND_FLAGS& operator|=(BIND_FLAGS& a, BIND_FLAGS b) { return a = a | b; }

enum USAGE : uint8_t { USAGE_IMMUTABLE, USAGE_DEFAULT, USAGE_DYNAMIC, USAGE_STAGING };
enum CPU_ACCESS_FLAGS : uint8_t { CPU_ACCESS_NONE = 0, CPU_ACCESS_READ = 1, CPU_ACCESS_WRITE = 2 };
enum MISC_TEXTURE_FLAGS : uint8_t { MISC_TEXTURE_FLAG_NONE = 0, MISC_TEXTURE_FLAG_GENERATE_MIPS = 1 };
enum BUFFER_MODE : uint8_t { BUFFER_MODE_UNDEFINED, BUFFER_MODE_FORMATTED, BUFFER_MODE_STRUCTURED, BUFFER_MODE_RAW };
enum MAP_TYPE : uint8_t { MAP_READ = 1, MAP_WRITE = 2, MAP_READ_WRITE = 3 };
enum MAP_FLAGS : uint8_t { MAP_FLAG_NONE = 0, MAP_FLAG_DO_NOT_WAIT = 1, MAP_FLAG_DISCARD = 2, MAP_FLAG_NO_OVERWRITE = 4 };

enum TEXTURE_VIEW_TYPE : uint8_t {
  TEXTURE_VIEW_UNDEFINED = 0,
  TEXTURE_VIEW_SHADER_RESOURCE,
  TEXTURE_VIEW_RENDER_TARGET,
  TEXTURE_VIEW_DEPTH_STENCIL,
  TEXTURE_VIEW_UNORDERED_ACCESS,
  TEXTURE_VIEW_COUNT,
};
enum BUFFER_VIEW_TYPE : uint8_t { BUFFER_VIEW_UNDEFINED = 0, BUFFER_VIEW_SHADER_RESOURCE, BUFFER_VIEW_UNORDERED_ACCESS };

enum FILTER_TYPE : uint8_t { FILTER_TYPE_UNKNOWN, FILTER_TYPE_POINT, FILTER_TYPE_LINEAR, FILTER_TYPE_ANISOTROPIC };
enum TEXTURE_ADDRESS_MODE : uint8_t { TEXTURE_ADDRESS_WRAP, TEXTURE_ADDRESS_MIRROR, TEXTURE_ADDRESS_CLAMP, TEXTURE_ADDRESS_BORDER };

enum SHADER_TYPE : uint32_t {
  SHADER_TYPE_UNKNOWN = 0,
  SHADER_TYPE_VERTEX = 1,
  SHADER_TYPE_PIXEL = 2,
  SHADER_TYPE_COMPUTE = 4,
};
constexpr SHADER_TYPE operator|(SHADER_TYPE a, SHADER_TYPE b) { return SHADER_TYPE(uint32_t(a) | uint32_t(b)); }
enum PIPELINE_TYPE : uint8_t { PIPELINE_TYPE_GRAPHICS, PIPELINE_TYPE_COMPUTE };
// Read and kept for the shape of the code only: here every variable can be set at any time.
enum SHADER_RESOURCE_VARIABLE_TYPE : uint8_t {
  SHADER_RESOURCE_VARIABLE_TYPE_STATIC,
  SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE,
  SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC,
};
enum SHADER_VARIABLE_FLAGS : uint8_t { SHADER_VARIABLE_FLAG_NONE = 0, SHADER_VARIABLE_FLAG_NO_DYNAMIC_BUFFERS = 1 };
enum PRIMITIVE_TOPOLOGY : uint8_t { PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, PRIMITIVE_TOPOLOGY_POINT_LIST };
enum CULL_MODE : uint8_t { CULL_MODE_UNDEFINED, CULL_MODE_NONE, CULL_MODE_FRONT, CULL_MODE_BACK };
enum COMPARISON_FUNCTION : uint8_t {
  COMPARISON_FUNC_NEVER,
  COMPARISON_FUNC_LESS,
  COMPARISON_FUNC_EQUAL,
  COMPARISON_FUNC_LESS_EQUAL,
  COMPARISON_FUNC_GREATER,
  COMPARISON_FUNC_NOT_EQUAL,
  COMPARISON_FUNC_GREATER_EQUAL,
  COMPARISON_FUNC_ALWAYS,
};
enum BLEND_FACTOR : uint8_t {
  BLEND_FACTOR_ZERO,
  BLEND_FACTOR_ONE,
  BLEND_FACTOR_SRC_COLOR,
  BLEND_FACTOR_INV_SRC_COLOR,
  BLEND_FACTOR_SRC_ALPHA,
  BLEND_FACTOR_INV_SRC_ALPHA,
  BLEND_FACTOR_DEST_ALPHA,
  BLEND_FACTOR_INV_DEST_ALPHA,
  BLEND_FACTOR_DEST_COLOR,
  BLEND_FACTOR_INV_DEST_COLOR,
};
enum BLEND_OPERATION : uint8_t {
  BLEND_OPERATION_ADD,
  BLEND_OPERATION_SUBTRACT,
  BLEND_OPERATION_REV_SUBTRACT,
  BLEND_OPERATION_MIN,
  BLEND_OPERATION_MAX,
};
enum COLOR_MASK : uint8_t { COLOR_MASK_NONE = 0, COLOR_MASK_RGB = 7, COLOR_MASK_ALPHA = 8, COLOR_MASK_ALL = 15 };
enum RESOURCE_STATE_TRANSITION_MODE : uint8_t {
  RESOURCE_STATE_TRANSITION_MODE_NONE,
  RESOURCE_STATE_TRANSITION_MODE_TRANSITION,
  RESOURCE_STATE_TRANSITION_MODE_VERIFY,
};
enum RESOURCE_STATE : uint32_t {
  RESOURCE_STATE_UNKNOWN = 0,
  RESOURCE_STATE_SHADER_RESOURCE,
  RESOURCE_STATE_UNORDERED_ACCESS,
  RESOURCE_STATE_RENDER_TARGET,
  RESOURCE_STATE_DEPTH_WRITE,
  RESOURCE_STATE_COPY_SOURCE,
  RESOURCE_STATE_COPY_DEST,
};
enum STATE_TRANSITION_FLAGS : uint8_t { STATE_TRANSITION_FLAG_NONE = 0, STATE_TRANSITION_FLAG_UPDATE_STATE = 1 };
enum DRAW_FLAGS : uint8_t { DRAW_FLAG_NONE = 0, DRAW_FLAG_VERIFY_ALL = 7 };
enum CLEAR_DEPTH_STENCIL_FLAGS : uint8_t { CLEAR_DEPTH_FLAG_NONE = 0, CLEAR_DEPTH_FLAG = 1, CLEAR_STENCIL_FLAG = 2 };
enum QUERY_TYPE : uint8_t { QUERY_TYPE_DURATION };
enum DEVICE_FEATURE_STATE : uint8_t { DEVICE_FEATURE_STATE_DISABLED, DEVICE_FEATURE_STATE_ENABLED };

// ---------------------------------------------------------------------------------------------------------------
// Counted objects.

class IObject {
 public:
  IObject(const IObject&) = delete;
  IObject& operator=(const IObject&) = delete;
  void AddRef() {
    if (owner_) return owner_->AddRef();
    refs_.fetch_add(1, std::memory_order_relaxed);
  }
  void Release() {
    if (owner_) return owner_->Release();
    if (refs_.fetch_sub(1, std::memory_order_acq_rel) == 1) delete this;
  }

 protected:
  IObject() = default;
  virtual ~IObject() = default;
  // A texture's or a buffer's own view shares the count of what it is a view of.
  IObject* owner_ = nullptr;

 private:
  std::atomic<uint32_t> refs_{0};
};

template <typename T>
class RefCntAutoPtr {
 public:
  RefCntAutoPtr() = default;
  RefCntAutoPtr(T* object) : object_(object) {  // (as the ported code writes it)
    if (object_) object_->AddRef();
  }
  RefCntAutoPtr(const RefCntAutoPtr& o) : RefCntAutoPtr(o.object_) {}
  RefCntAutoPtr(RefCntAutoPtr&& o) noexcept : object_(std::exchange(o.object_, nullptr)) {}
  ~RefCntAutoPtr() { Release(); }
  RefCntAutoPtr& operator=(const RefCntAutoPtr& o) { return *this = o.object_; }
  RefCntAutoPtr& operator=(RefCntAutoPtr&& o) noexcept {
    T* taken = std::exchange(o.object_, nullptr);
    Release();
    object_ = taken;
    return *this;
  }
  RefCntAutoPtr& operator=(T* object) {
    if (object) object->AddRef();
    T* old = std::exchange(object_, object);
    if (old) old->Release();
    return *this;
  }
  void Release() {
    if (T* old = std::exchange(object_, nullptr)) old->Release();
  }
  void swap(RefCntAutoPtr& o) { std::swap(object_, o.object_); }
  T* RawPtr() const { return object_; }
  T* operator->() const { return object_; }
  T& operator*() const { return *object_; }
  operator T*() const { return object_; }
  // For a call that makes an object: what was held is let go first.
  T** operator&() {
    Release();
    return &object_;
  }

 private:
  T* object_ = nullptr;
};

class IDeviceObject : public IObject {
 public:
  enum class Kind : uint8_t { kTexture, kTextureView, kBuffer, kBufferView, kSampler, kOther };
  Kind kind() const { return kind_; }

 protected:
  explicit IDeviceObject(Kind kind) : kind_(kind) {}

 private:
  Kind kind_;
};

// ---------------------------------------------------------------------------------------------------------------
// Descriptions.

struct DeviceObjectAttribs {
  const char* Name = nullptr;
};

struct TextureDesc : DeviceObjectAttribs {
  RESOURCE_DIMENSION Type = RESOURCE_DIM_UNDEFINED;
  Uint32 Width = 0;
  Uint32 Height = 0;
  union {
    Uint32 ArraySize = 1;
    Uint32 Depth;
  };
  TEXTURE_FORMAT Format = TEX_FORMAT_UNKNOWN;
  Uint32 MipLevels = 1;  // 0: the whole chain
  Uint32 SampleCount = 1;
  BIND_FLAGS BindFlags = BIND_NONE;
  USAGE Usage = USAGE_DEFAULT;
  CPU_ACCESS_FLAGS CPUAccessFlags = CPU_ACCESS_NONE;
  MISC_TEXTURE_FLAGS MiscFlags = MISC_TEXTURE_FLAG_NONE;
};

struct TextureSubResData {
  const void* pData = nullptr;
  Uint64 Stride = 0;
  Uint64 DepthStride = 0;
  TextureSubResData() = default;
  TextureSubResData(const void* data, Uint64 stride, Uint64 depth_stride = 0)
      : pData(data), Stride(stride), DepthStride(depth_stride) {}
};
struct TextureData {
  const TextureSubResData* pSubResources = nullptr;  // each layer's levels, one layer after another
  Uint32 NumSubresources = 0;
  TextureData() = default;
  TextureData(const TextureSubResData* subresources, Uint32 count) : pSubResources(subresources), NumSubresources(count) {}
};

struct TextureViewDesc : DeviceObjectAttribs {
  TEXTURE_VIEW_TYPE ViewType = TEXTURE_VIEW_UNDEFINED;
  RESOURCE_DIMENSION TextureDim = RESOURCE_DIM_UNDEFINED;  // undefined: the texture's own
  TEXTURE_FORMAT Format = TEX_FORMAT_UNKNOWN;              // unknown: the texture's own
  Uint32 MostDetailedMip = 0;
  Uint32 NumMipLevels = 0;  // 0: the rest (a target: one)
  union {
    Uint32 FirstArraySlice = 0;
    Uint32 FirstDepthSlice;
  };
  union {
    Uint32 NumArraySlices = 0;  // 0: the rest
    Uint32 NumDepthSlices;
  };
  VkComponentMapping Swizzle = {};  // what a program reads as r, g, b and a, for a view that is read alone (ours)
};

struct BufferDesc : DeviceObjectAttribs {
  Uint64 Size = 0;
  BIND_FLAGS BindFlags = BIND_NONE;
  USAGE Usage = USAGE_DEFAULT;
  CPU_ACCESS_FLAGS CPUAccessFlags = CPU_ACCESS_NONE;
  BUFFER_MODE Mode = BUFFER_MODE_UNDEFINED;
  Uint32 ElementByteStride = 0;
};
struct BufferData {
  const void* pData = nullptr;
  Uint64 DataSize = 0;
  BufferData() = default;
  BufferData(const void* data, Uint64 size) : pData(data), DataSize(size) {}
};

struct SamplerDesc : DeviceObjectAttribs {
  FILTER_TYPE MinFilter = FILTER_TYPE_LINEAR;
  FILTER_TYPE MagFilter = FILTER_TYPE_LINEAR;
  FILTER_TYPE MipFilter = FILTER_TYPE_LINEAR;
  TEXTURE_ADDRESS_MODE AddressU = TEXTURE_ADDRESS_CLAMP;
  TEXTURE_ADDRESS_MODE AddressV = TEXTURE_ADDRESS_CLAMP;
  TEXTURE_ADDRESS_MODE AddressW = TEXTURE_ADDRESS_CLAMP;
  Float32 MipLODBias = 0.0f;
  Float32 MinLOD = 0.0f;
  Float32 MaxLOD = 3.402823466e+38f;
  Uint32 MaxAnisotropy = 0;  // with FILTER_TYPE_ANISOTROPIC as the MinFilter
};
struct ImmutableSamplerDesc {
  SHADER_TYPE ShaderStages = SHADER_TYPE_UNKNOWN;
  const char* SamplerOrTextureName = nullptr;
  SamplerDesc Desc;
};
struct ShaderResourceVariableDesc {
  SHADER_TYPE ShaderStages = SHADER_TYPE_UNKNOWN;
  const char* Name = nullptr;
  SHADER_RESOURCE_VARIABLE_TYPE Type = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  SHADER_VARIABLE_FLAGS Flags = SHADER_VARIABLE_FLAG_NONE;
};
struct ShaderResourceDesc {
  const char* Name = nullptr;
  Uint32 ArraySize = 0;
};

struct ShaderDesc : DeviceObjectAttribs {
  SHADER_TYPE ShaderType = SHADER_TYPE_UNKNOWN;
  bool UseCombinedTextureSamplers = true;  // (every shader here does)
};
struct ShaderCreateInfo {
  ShaderDesc Desc;
  const void* ByteCode = nullptr;  // SPIR-V, with its names
  size_t ByteCodeSize = 0;
};

struct PipelineResourceLayoutDesc {
  SHADER_RESOURCE_VARIABLE_TYPE DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  Uint32 NumVariables = 0;
  const ShaderResourceVariableDesc* Variables = nullptr;
  Uint32 NumImmutableSamplers = 0;
  const ImmutableSamplerDesc* ImmutableSamplers = nullptr;
};
struct PipelineStateDesc : DeviceObjectAttribs {
  PIPELINE_TYPE PipelineType = PIPELINE_TYPE_GRAPHICS;
  PipelineResourceLayoutDesc ResourceLayout;
};
struct RenderTargetBlendDesc {
  Bool BlendEnable = False;
  BLEND_FACTOR SrcBlend = BLEND_FACTOR_ONE;
  BLEND_FACTOR DestBlend = BLEND_FACTOR_ZERO;
  BLEND_OPERATION BlendOp = BLEND_OPERATION_ADD;
  BLEND_FACTOR SrcBlendAlpha = BLEND_FACTOR_ONE;
  BLEND_FACTOR DestBlendAlpha = BLEND_FACTOR_ZERO;
  BLEND_OPERATION BlendOpAlpha = BLEND_OPERATION_ADD;
  COLOR_MASK RenderTargetWriteMask = COLOR_MASK_ALL;
};
inline constexpr uint32_t kMaxRenderTargets = 8;
struct BlendStateDesc {
  Bool IndependentBlendEnable = False;
  RenderTargetBlendDesc RenderTargets[kMaxRenderTargets];
};
struct RasterizerStateDesc {
  CULL_MODE CullMode = CULL_MODE_BACK;
  Bool FrontCounterClockwise = False;
  Bool DepthClipEnable = True;
};
struct DepthStencilStateDesc {
  Bool DepthEnable = True;
  Bool DepthWriteEnable = True;
  COMPARISON_FUNCTION DepthFunc = COMPARISON_FUNC_LESS;
};
struct GraphicsPipelineDesc {
  BlendStateDesc BlendDesc;
  RasterizerStateDesc RasterizerDesc;
  DepthStencilStateDesc DepthStencilDesc;
  PRIMITIVE_TOPOLOGY PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  Uint8 NumRenderTargets = 0;
  TEXTURE_FORMAT RTVFormats[kMaxRenderTargets] = {};
  TEXTURE_FORMAT DSVFormat = TEX_FORMAT_UNKNOWN;
  struct {
    Uint32 Count = 1;  // more: the pass draws into multisampled twins of the draw path's targets
  } SmplDesc;
};
// A value of a specialization constant, by the constant's name in the shader. A name a shader does not have is not an
// error.
struct SpecializationConstant {
  const char* Name = nullptr;
  Uint32 Value = 0;  // a bool, an int, or a float's bits
};
class IShader;
class IPipelineState;
struct GraphicsPipelineStateCreateInfo {
  PipelineStateDesc PSODesc;
  GraphicsPipelineDesc GraphicsPipeline;
  IShader* pVS = nullptr;
  IShader* pPS = nullptr;
  const SpecializationConstant* pSpecializationConstants = nullptr;
  Uint32 NumSpecializationConstants = 0;
  // Ours: another pipeline of the same programs and the same samplers. This one takes what is committed for that one, so
  // a change between them binds the pipeline and nothing else.
  IPipelineState* ThingsOf = nullptr;
};
struct ComputePipelineStateCreateInfo {
  PipelineStateDesc PSODesc;
  IShader* pCS = nullptr;
  const SpecializationConstant* pSpecializationConstants = nullptr;
  Uint32 NumSpecializationConstants = 0;
  bool FromAnyGroup = false;  // ours: DispatchComputeAttribs::FirstGroupX may be used with it
  ComputePipelineStateCreateInfo() { PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE; }
};

struct Viewport {
  Float32 TopLeftX = 0.0f, TopLeftY = 0.0f, Width = 0.0f, Height = 0.0f, MinDepth = 0.0f, MaxDepth = 1.0f;
  Viewport() = default;
  Viewport(Float32 x, Float32 y, Float32 width, Float32 height, Float32 near_depth = 0.0f, Float32 far_depth = 1.0f)
      : TopLeftX(x), TopLeftY(y), Width(width), Height(height), MinDepth(near_depth), MaxDepth(far_depth) {}
};
struct Rect {
  Int32 left = 0, top = 0, right = 0, bottom = 0;
};
struct Box {
  Uint32 MinX = 0, MaxX = 0, MinY = 0, MaxY = 0, MinZ = 0, MaxZ = 1;
  Box() = default;
  Box(Uint32 x0, Uint32 x1, Uint32 y0, Uint32 y1, Uint32 z0 = 0, Uint32 z1 = 1)
      : MinX(x0), MaxX(x1), MinY(y0), MaxY(y1), MinZ(z0), MaxZ(z1) {}
};
struct DrawAttribs {
  Uint32 NumVertices = 0;
  DRAW_FLAGS Flags = DRAW_FLAG_NONE;
  Uint32 NumInstances = 1;
  Uint32 StartVertexLocation = 0;
  DrawAttribs() = default;
  DrawAttribs(Uint32 vertices, DRAW_FLAGS flags, Uint32 instances = 1)
      : NumVertices(vertices), Flags(flags), NumInstances(instances) {}
};
struct DispatchComputeAttribs {
  Uint32 ThreadGroupCountX = 1, ThreadGroupCountY = 1, ThreadGroupCountZ = 1;
  Uint32 FirstGroupX = 0;  // ours: gl_WorkGroupID begins with it
  DispatchComputeAttribs() = default;
  DispatchComputeAttribs(Uint32 x, Uint32 y, Uint32 z = 1) : ThreadGroupCountX(x), ThreadGroupCountY(y), ThreadGroupCountZ(z) {}
};
struct MappedTextureSubresource {
  void* pData = nullptr;
  Uint64 Stride = 0;
  Uint64 DepthStride = 0;
};
class ITexture;
class ITextureView;
class IBuffer;
class IBufferView;
struct CopyTextureAttribs {
  ITexture* pSrcTexture = nullptr;
  Uint32 SrcMipLevel = 0;
  Uint32 SrcSlice = 0;
  const Box* pSrcBox = nullptr;  // null: the whole level
  RESOURCE_STATE_TRANSITION_MODE SrcTextureTransitionMode = RESOURCE_STATE_TRANSITION_MODE_NONE;
  ITexture* pDstTexture = nullptr;
  Uint32 DstMipLevel = 0;
  Uint32 DstSlice = 0;
  Uint32 DstX = 0, DstY = 0, DstZ = 0;
  RESOURCE_STATE_TRANSITION_MODE DstTextureTransitionMode = RESOURCE_STATE_TRANSITION_MODE_NONE;
  CopyTextureAttribs() = default;
  CopyTextureAttribs(ITexture* from, RESOURCE_STATE_TRANSITION_MODE from_mode, ITexture* to,
                     RESOURCE_STATE_TRANSITION_MODE to_mode)
      : pSrcTexture(from), SrcTextureTransitionMode(from_mode), pDstTexture(to), DstTextureTransitionMode(to_mode) {}
};
struct StateTransitionDesc {
  IDeviceObject* pResource = nullptr;
  RESOURCE_STATE OldState = RESOURCE_STATE_UNKNOWN;
  RESOURCE_STATE NewState = RESOURCE_STATE_UNKNOWN;
  STATE_TRANSITION_FLAGS Flags = STATE_TRANSITION_FLAG_NONE;
  StateTransitionDesc() = default;
  StateTransitionDesc(IDeviceObject* resource, RESOURCE_STATE before, RESOURCE_STATE after,
                      STATE_TRANSITION_FLAGS flags = STATE_TRANSITION_FLAG_NONE)
      : pResource(resource), OldState(before), NewState(after), Flags(flags) {}
};
struct QueryDesc : DeviceObjectAttribs {
  QUERY_TYPE Type = QUERY_TYPE_DURATION;
};
struct QueryDataDuration {
  QUERY_TYPE Type = QUERY_TYPE_DURATION;
  Uint64 Duration = 0;   // in ticks
  Uint64 Frequency = 0;  // ticks a second
};
struct DeviceFeatures {
  DEVICE_FEATURE_STATE DurationQueries = DEVICE_FEATURE_STATE_DISABLED;
};
struct RenderDeviceInfo {
  DeviceFeatures Features;
};

// ---------------------------------------------------------------------------------------------------------------
// The objects.

class IRenderDevice;
class IDeviceContext;

// Where the last use left an image or a buffer.
struct Usage {
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkAccessFlags access = 0;
};

class ISampler : public IDeviceObject {
 public:
  VkSampler handle() const { return handle_; }
  uint64_t id() const { return id_; }

 private:
  friend class IRenderDevice;
  ISampler(VkSampler handle, uint64_t id) : IDeviceObject(Kind::kSampler), handle_(handle), id_(id) {}
  VkSampler handle_;  // the device's, made once for each description
  uint64_t id_;
};

class ITextureView : public IDeviceObject {
 public:
  const TextureViewDesc& GetDesc() const { return desc_; }
  ITexture* GetTexture() const { return texture_; }
  void SetSampler(ISampler* sampler) { sampler_ = sampler; }
  ISampler* GetSampler() const { return sampler_; }
  VkImageView handle() const { return handle_; }
  uint64_t id() const { return id_; }

 private:
  friend class IRenderDevice;
  friend class IDeviceContext;
  friend class ITexture;
  ITextureView(IRenderDevice& device, ITexture* texture, const TextureViewDesc& desc, bool own);
  ~ITextureView() override;

  IRenderDevice& device_;
  ITexture* texture_;
  RefCntAutoPtr<IObject> hold_;  // the texture, for a view that is not its own
  TextureViewDesc desc_;
  RefCntAutoPtr<ISampler> sampler_;
  VkImageView handle_ = VK_NULL_HANDLE;
  bool foreign_ = false;  // the handle belongs to somebody else
  uint64_t id_ = 0;       // never given twice
};

// An image made elsewhere (a target of the draw path), used here with its layout given and taken back. With no `image`,
// a `sampled` view alone of one that stays in the shaders' read only layout: no barrier is made for it.
struct ImportedImage {
  const char* name = nullptr;
  VkImage image = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0, layers = 1, mips = 1;
  bool cube = false;
  bool array = false;                       // the sampled view is a 2D array
  VkImageView attachment = VK_NULL_HANDLE;  // null: made here if asked for
  VkImageView sampled = VK_NULL_HANDLE;
  BIND_FLAGS bind = BIND_SHADER_RESOURCE;
  uint32_t samples = 1;
};

class ITexture : public IDeviceObject {
 public:
  const TextureDesc& GetDesc() const { return desc_; }
  // The texture's own view of that kind, null when its bind flags do not have it.
  ITextureView* GetDefaultView(TEXTURE_VIEW_TYPE type) const { return views_[type]; }
  void CreateView(const TextureViewDesc& desc, ITextureView** out);
  VkImage image() const { return image_; }
  VkImageAspectFlags aspects() const { return aspects_; }
  // An imported image's place in the frame, given before its first use here and read back after the last.
  const Usage& usage() const { return usage_; }
  void set_usage(const Usage& usage) { usage_ = usage; }

 private:
  friend class IRenderDevice;
  friend class IDeviceContext;
  friend class ITextureView;
  ITexture(IRenderDevice& device, const TextureDesc& desc);
  ~ITexture() override;

  IRenderDevice& device_;
  TextureDesc desc_;
  std::string name_;
  VkImage image_ = VK_NULL_HANDLE;
  backend::Image memory_;  // empty for an imported image
  VkImageAspectFlags aspects_ = VK_IMAGE_ASPECT_COLOR_BIT;
  // (Depth too: the draw path samples its targets in this layout.)
  static constexpr VkImageLayout read_layout_ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  Usage usage_;
  bool by_levels_ = false;  // between begin_levels and end_levels its barriers are made there
  uint64_t batch_ = 0;  // the batch of barriers that holds one of this image, and which it is
  uint32_t batch_index_ = 0;
  ITextureView* views_[TEXTURE_VIEW_COUNT] = {};
  // USAGE_STAGING: the copies.
  struct Copy {
    backend::Buffer buffer;
    uint64_t epoch = 0;  // the epoch of the copy into it, 0 for none yet
  };
  std::vector<Copy> copies_;
  int32_t newest_ = -1;
  int32_t mapped_ = -1;
  Uint64 stride_ = 0, slice_stride_ = 0;
};

class IBufferView : public IDeviceObject {
 public:
  IBuffer* GetBuffer() const { return buffer_; }

 private:
  friend class IBuffer;
  explicit IBufferView(IBuffer* buffer);
  IBuffer* buffer_;
};

class IBuffer : public IDeviceObject {
 public:
  const BufferDesc& GetDesc() const { return desc_; }
  IBufferView* GetDefaultView(BUFFER_VIEW_TYPE type) const {
    return type == BUFFER_VIEW_SHADER_RESOURCE ? read_view_ : type == BUFFER_VIEW_UNORDERED_ACCESS ? write_view_ : nullptr;
  }

 private:
  friend class IRenderDevice;
  friend class IDeviceContext;
  IBuffer(IRenderDevice& device, const BufferDesc& desc);
  ~IBuffer() override;

  // A piece of memory the buffer stands in now. USAGE_DEFAULT and USAGE_IMMUTABLE have one; the others take the next free
  // one at a map (USAGE_DYNAMIC, a staging buffer written by the CPU) or at a copy (a staging buffer read by it).
  struct Piece {
    uint32_t block = 0;
    VkDeviceSize offset = 0;
    uint64_t epoch = 0;  // the last epoch it was used in
  };
  struct Block {
    backend::Buffer buffer;
    uint64_t id = 0;
  };
  Piece& take(uint64_t open_epoch);
  bool grow();
  const Piece& now() const { return pieces_[size_t(current_)]; }
  VkBuffer handle() const { return blocks_[now().block].buffer.handle; }
  uint64_t block_id() const { return blocks_[now().block].id; }
  uint8_t* data(const Piece& piece) const {
    uint8_t* base = blocks_[piece.block].buffer.data();
    return base ? base + piece.offset : nullptr;
  }

  IRenderDevice& device_;
  BufferDesc desc_;
  std::string name_;
  VkDeviceSize step_ = 0;  // a piece's size with its alignment
  std::vector<Block> blocks_;
  std::vector<Piece> pieces_;
  int32_t current_ = -1;
  int32_t mapped_ = -1;
  Usage usage_;
  IBufferView* read_view_ = nullptr;
  IBufferView* write_view_ = nullptr;
};

// What a shader binds, read from its SPIR-V.
struct ShaderBinding {
  std::string name;
  VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
  uint32_t count = 1;
  uint32_t binding_word = 0;  // where the SPIR-V holds its binding number, to be written over
  uint32_t set_word = 0;
  VkImageViewType view = VK_IMAGE_VIEW_TYPE_2D;  // an image's
  bool writes = false;                           // a storage image or buffer the shader may write
};
struct ShaderSpecialization {
  std::string name;
  uint32_t id = 0;
};

class IShader : public IDeviceObject {
 public:
  const ShaderDesc& GetDesc() const { return desc_; }
  const std::vector<ShaderBinding>& bindings() const { return bindings_; }

 private:
  friend class IRenderDevice;
  friend class IPipelineState;
  IShader() : IDeviceObject(Kind::kOther) {}
  bool reflect(std::string* error);
  ShaderDesc desc_;
  std::string name_;
  std::vector<uint32_t> words_;
  std::vector<ShaderBinding> bindings_;
  std::vector<ShaderSpecialization> specializations_;
};

class IPipelineState;

class IShaderResourceVariable {
 public:
  void Set(IDeviceObject* object) { SetArray(&object, 0, 1); }
  void SetArray(IDeviceObject* const* objects, Uint32 first, Uint32 count);
  void GetResourceDesc(ShaderResourceDesc& desc) const;

 private:
  friend class IPipelineState;
  friend class IRenderDevice;
  friend class IShaderResourceBinding;
  std::vector<RefCntAutoPtr<IDeviceObject>>* slots_ = nullptr;
  uint32_t first_ = 0, count_ = 0;
  const char* name_ = nullptr;
};

class IShaderResourceBinding : public IDeviceObject {
 public:
  // Null when the program does not use the name, as the ported code expects.
  IShaderResourceVariable* GetVariableByName(SHADER_TYPE type, const char* name);
  Uint32 GetVariableCount(SHADER_TYPE type) const;
  IShaderResourceVariable* GetVariableByIndex(SHADER_TYPE type, Uint32 index);
  // Everything the other binding holds under a name this program has too: a variant of the same program.
  void CopyFrom(const IShaderResourceBinding* from);

 private:
  friend class IPipelineState;
  friend class IDeviceContext;
  explicit IShaderResourceBinding(IPipelineState* pipeline);
  ~IShaderResourceBinding() override;
  RefCntAutoPtr<IPipelineState> pipeline_;
  std::vector<RefCntAutoPtr<IDeviceObject>> slots_;
  std::vector<IShaderResourceVariable> variables_;
};

class IPipelineState : public IDeviceObject {
 public:
  const PipelineStateDesc& GetDesc() const { return desc_; }
  void CreateShaderResourceBinding(IShaderResourceBinding** out, bool init_static = false);
  // A thing every binding of the program starts with.
  IShaderResourceVariable* GetStaticVariableByName(SHADER_TYPE type, const char* name);

 private:
  friend class IRenderDevice;
  friend class IDeviceContext;
  friend class IShaderResourceBinding;
  explicit IPipelineState(IRenderDevice& device) : IDeviceObject(Kind::kOther), device_(device) {}
  ~IPipelineState() override;

  struct Binding {
    std::string name;
    VkDescriptorType type;
    uint32_t count = 1;
    VkShaderStageFlags stages = 0;
    VkImageViewType view = VK_IMAGE_VIEW_TYPE_2D;
    bool writes = false;
    bool own_sampler = false;  // no immutable one: the view's
    uint32_t first_slot = 0;
  };
  struct Set {
    std::vector<uint64_t> key;
    VkDescriptorSet handle = VK_NULL_HANDLE;
    uint64_t epoch = 0;  // the last it was bound in
  };
  // The set that holds these things, null when none does; then one is made or written for them.
  VkDescriptorSet known_set(const std::vector<uint64_t>& key, uint64_t open_epoch);
  VkDescriptorSet new_set(const std::vector<uint64_t>& key, const VkWriteDescriptorSet* writes, uint32_t count,
                          uint64_t open_epoch);
  bool grow();

  IRenderDevice& device_;
  PipelineStateDesc desc_;
  std::string name_;
  bool compute_ = false;
  VkPipeline handle_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  RefCntAutoPtr<IPipelineState> things_;  // whose layouts, bindings and sets it takes; null: its own
  std::vector<Binding> bindings_;
  uint32_t slot_count_ = 0;
  std::vector<RefCntAutoPtr<IDeviceObject>> static_slots_;
  std::vector<IShaderResourceVariable> static_variables_;
  std::vector<VkDescriptorPool> pools_;
  std::vector<Set> sets_;
  size_t last_set_ = 0;
};

class IQuery : public IDeviceObject {
 public:
  // The newest measure the GPU has finished; false when there is none yet.
  bool GetData(void* data, Uint32 size, bool invalidate = true);

 private:
  friend class IRenderDevice;
  friend class IDeviceContext;
  explicit IQuery(IRenderDevice& device) : IDeviceObject(Kind::kOther), device_(device) {}
  ~IQuery() override;
  static constexpr uint32_t kPairs = 6;
  IRenderDevice& device_;
  VkQueryPool pool_ = VK_NULL_HANDLE;
  uint32_t next_ = 0;
  int32_t open_ = -1;
  uint64_t epochs_[kPairs] = {};  // the epoch a pair ended in, 0 for none
};

// ---------------------------------------------------------------------------------------------------------------
// The device: what makes things, and what waits for the GPU before it destroys them.

class IRenderDevice {
 public:
  IRenderDevice() = default;
  IRenderDevice(const IRenderDevice&) = delete;
  IRenderDevice& operator=(const IRenderDevice&) = delete;
  ~IRenderDevice() { shutdown(); }

  void create(backend::Device& device, backend::Allocator& allocator, backend::Queue& queue);
  // The GPU must be idle and every object released.
  void shutdown();

  void CreateTexture(const TextureDesc& desc, const TextureData* data, ITexture** out);
  void CreateBuffer(const BufferDesc& desc, const BufferData* data, IBuffer** out);
  void CreateSampler(const SamplerDesc& desc, ISampler** out);
  void CreateShader(const ShaderCreateInfo& info, IShader** out);
  void CreateGraphicsPipelineState(const GraphicsPipelineStateCreateInfo& info, IPipelineState** out);
  void CreateComputePipelineState(const ComputePipelineStateCreateInfo& info, IPipelineState** out);
  void CreateQuery(const QueryDesc& desc, IQuery** out);
  RenderDeviceInfo GetDeviceInfo() const;
  void Import(const ImportedImage& image, ITexture** out);

  // The recipe of a pipeline is the text of its description. `program` gives its programs by their names.
  static std::string recipe(const GraphicsPipelineStateCreateInfo& info);
  using ProgramByName = std::function<RefCntAutoPtr<IShader>(const char*)>;
  void CreatePipelineState(const std::string& recipe, const ProgramByName& program, IPipelineState** out);
  // Has the program's workers make pipelines before a frame asks for them (backend/pool.h). The first `first` recipes
  // are what a level's first pictures draw with: they get `turn`. The others are made behind all else. A Create call with the
  // same description then has what was made, or waits for the worker that has it in hand. Without workers nothing is made
  // ahead. A later call takes the place of the one before.
  void make_ahead(const std::vector<std::string>& recipes, size_t first, const ProgramByName& program,
                  backend::Pool::Turn turn = backend::Pool::Turn::kNext);
  // Whether they are there.
  bool ahead_there(bool first_only = false) const;
  // Some more of them, for what is switched on later than the list was given, and whether all of these are there.
  void make_more_ahead(std::vector<std::string> recipes, const ProgramByName& program,
                       backend::Pool::Turn turn = backend::Pool::Turn::kNext);
  bool more_there() const;
  // The recipes of the pipelines that were asked for, each once, in their order: for the tools that write the lists.
  std::vector<std::string> asked() const;

  backend::Device& vulkan() const { return *device_; }
  backend::Allocator& allocator() const { return *allocator_; }
  // What its textures hold of the card's memory.
  struct Held {
    uint64_t bytes = 0;
    uint32_t textures = 0;
  };
  Held held() const { return {held_bytes_.load(std::memory_order_relaxed), held_textures_.load(std::memory_order_relaxed)}; }

  // The epochs: everything recorded between two submits is one. `submitted` says which point of the queue the open
  // epoch ended with. A thing used in an epoch is free once that epoch has passed.
  uint64_t open_epoch() const { return open_.load(std::memory_order_acquire); }
  void submitted(uint64_t point);
  bool passed(uint64_t epoch);
  // Destroys what was released and is no longer used. Called at each submit.
  void collect();

  struct Stats {
    uint64_t barriers = 0, barrier_calls = 0, passes = 0, draws = 0, dispatches = 0, sets_written = 0, sets_bound = 0;
    uint64_t pieces = 0;
  };
  Stats stats;
  // For a test: changes a program's words before they are read.
  std::function<void(std::vector<uint32_t>&)> on_program;

 private:
  friend class ITexture;
  friend class ITextureView;
  friend class IBuffer;
  friend class IPipelineState;
  friend class IQuery;
  friend class IDeviceContext;

  struct Gone {
    uint64_t epoch;
    std::function<void()> destroy;
  };
  void let_go(std::function<void()> destroy);
  uint64_t next_id() { return ids_.fetch_add(1, std::memory_order_relaxed) + 1; }

  // A render pass of these formats. `loads`: two bits an attachment (0 load, 1 clear, 2 do not care), the depth last.
  VkRenderPass render_pass(const TEXTURE_FORMAT* colors, uint32_t count, TEXTURE_FORMAT depth, uint32_t loads,
                           uint32_t samples = 1);
  VkFramebuffer framebuffer(ITextureView* const* colors, uint32_t count, ITextureView* depth, uint32_t width,
                            uint32_t height);
  void forget_view(uint64_t id);
  bool finish_pipeline(IPipelineState& pipeline, IShader* const* shaders, uint32_t count, const PipelineStateDesc& desc,
                       IPipelineState* things, std::vector<std::vector<uint32_t>>& words);
  VkSampler sampler(const SamplerDesc& desc, uint64_t* id);
  // What a program reads where nothing was bound: a texel of zero of each kind of view.
  ITextureView* nothing(VkImageViewType type);

  void make(const GraphicsPipelineStateCreateInfo& info, IPipelineState** out);
  void make(const ComputePipelineStateCreateInfo& info, IPipelineState** out);
  void note_asked(std::string recipe);
  void stop_ahead();

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  backend::Queue* queue_ = nullptr;

  std::atomic<uint64_t> ids_{0};
  std::atomic<uint64_t> held_bytes_{0};
  std::atomic<uint32_t> held_textures_{0};
  std::atomic<uint64_t> open_{1};
  std::atomic<uint64_t> passed_{0};
  std::mutex epochs_lock_;
  std::deque<std::pair<uint64_t, uint64_t>> submitted_;  // epoch, point

  std::mutex gone_lock_;
  std::deque<Gone> gone_;

  struct PassKey {
    std::array<uint32_t, kMaxRenderTargets + 4> words;
    bool operator<(const PassKey& o) const { return words < o.words; }
  };
  std::mutex passes_lock_;
  std::map<PassKey, VkRenderPass> passes_;
  struct FramebufferKey {
    std::array<uint64_t, kMaxRenderTargets + 1> views;
    bool operator<(const FramebufferKey& o) const { return views < o.views; }
  };
  std::map<FramebufferKey, VkFramebuffer> framebuffers_;

  struct SamplerKey {
    std::array<uint32_t, 10> words;
    bool operator<(const SamplerKey& o) const { return words < o.words; }
  };
  std::mutex samplers_lock_;
  std::map<SamplerKey, std::pair<VkSampler, uint64_t>> samplers_;

  using Rehearsal = std::shared_ptr<const backend::Pool::Rehearsal>;
  Rehearsal rehearse(std::vector<std::string> recipes, const ProgramByName& program, backend::Pool::Turn turn);
  Rehearsal ahead_[2];           // the first ones, and the others
  std::vector<Rehearsal> more_;  // each asked for later
  mutable std::mutex asked_lock_;
  std::set<std::string> asked_;
  std::vector<std::string> asked_in_order_;

  std::mutex nothing_lock_;
  RefCntAutoPtr<ITexture> nothing_[4];

  // The first contents of textures and buffers, copied at the start of the next recorded work.
  struct Upload {
    RefCntAutoPtr<ITexture> texture;
    RefCntAutoPtr<IBuffer> buffer;
    backend::Buffer staging;
    std::vector<VkBufferImageCopy> regions;
    VkDeviceSize size = 0;
  };
  std::mutex uploads_lock_;
  std::vector<Upload> uploads_;
  std::atomic<bool> uploads_waiting_{false};
};

// ---------------------------------------------------------------------------------------------------------------
// The context: what records.

class IDeviceContext {
 public:
  explicit IDeviceContext(IRenderDevice& device) : device_(device) {}
  IDeviceContext(const IDeviceContext&) = delete;
  IDeviceContext& operator=(const IDeviceContext&) = delete;

  // Recording goes into this command buffer (in the recording state, outside a render pass) until `end`, which leaves
  // it outside a render pass with every barrier recorded.
  void begin(VkCommandBuffer cmd);
  void end();
  VkCommandBuffer command_buffer() const { return cmd_; }
  // Submits what was recorded, waits for the GPU and begins again: set by who owns the command buffer (the tests).
  void set_flush(std::function<void()> flush) { flush_ = std::move(flush); }
  // For a test that measures: told before and after each draw, dispatch, copy and row of mips, with the pipeline's or the
  // texture's name, and with the size of what a draw covers (else none).
  using Watch = std::function<void(const char* name, uint32_t width, uint32_t height, bool before)>;
  void set_watch(Watch watch) { watch_ = std::move(watch); }

  void SetRenderTargets(Uint32 count, ITextureView* const* targets, ITextureView* depth, RESOURCE_STATE_TRANSITION_MODE mode);
  void SetViewports(Uint32 count, const Viewport* viewports, Uint32 width, Uint32 height);
  void SetScissorRects(Uint32 count, const Rect* rects, Uint32 width, Uint32 height);
  void SetPipelineState(IPipelineState* pipeline);
  void CommitShaderResources(IShaderResourceBinding* binding, RESOURCE_STATE_TRANSITION_MODE mode);
  void Draw(const DrawAttribs& attribs);
  void DispatchCompute(const DispatchComputeAttribs& attribs);
  void ClearRenderTarget(ITextureView* view, const float* rgba, RESOURCE_STATE_TRANSITION_MODE mode);
  void ClearDepthStencil(ITextureView* view, CLEAR_DEPTH_STENCIL_FLAGS flags, float depth, Uint8 stencil,
                         RESOURCE_STATE_TRANSITION_MODE mode);
  void CopyTexture(const CopyTextureAttribs& attribs);
  void CopyBuffer(IBuffer* from, Uint64 from_offset, RESOURCE_STATE_TRANSITION_MODE from_mode, IBuffer* to,
                  Uint64 to_offset, Uint64 size, RESOURCE_STATE_TRANSITION_MODE to_mode);
  void UpdateBuffer(IBuffer* buffer, Uint64 offset, Uint64 size, const void* data, RESOURCE_STATE_TRANSITION_MODE mode);
  // The address of the mapped memory, null when there is nothing to read yet.
  void MapBuffer(IBuffer* buffer, MAP_TYPE type, MAP_FLAGS flags, PVoid& data);
  template <typename T>
  void MapBuffer(IBuffer* buffer, MAP_TYPE type, MAP_FLAGS flags, T*& data) {
    PVoid raw = nullptr;
    MapBuffer(buffer, type, flags, raw);
    data = static_cast<T*>(raw);
  }
  void UnmapBuffer(IBuffer* buffer, MAP_TYPE type);
  void MapTextureSubresource(ITexture* texture, Uint32 mip, Uint32 slice, MAP_TYPE type, MAP_FLAGS flags, const Box* region,
                             MappedTextureSubresource& out);
  void UnmapTextureSubresource(ITexture* texture, Uint32 mip, Uint32 slice);
  void GenerateMips(ITextureView* view);
  void GenerateMips(ITextureView* const* views, size_t count);  // of several images, side by side
  // Passes that draw the levels of an image one after the other and read the level above, what is not drawn staying as it was:
  // begin_levels, for each level from the second on its pass and then level_drawn, and end_levels, after which all of it is
  // to be read in a pixel shader.
  void begin_levels(ITexture* t);
  void level_drawn(ITexture* t, uint32_t level);
  void end_levels(ITexture* t, uint32_t drawn);  // the last level drawn
  void TransitionResourceStates(Uint32 count, const StateTransitionDesc* transitions);
  void BeginQuery(IQuery* query);
  void EndQuery(IQuery* query);
  void Flush();
  void WaitForIdle();

  // For what is recorded beside this layer: takes a texture to a use now (its barrier goes out with the next work, or
  // at `end`).
  void use(ITexture* texture, VkImageLayout layout, VkPipelineStageFlags stages, VkAccessFlags access);
  // Before `use` of a texture that was just made with its contents: they go into it now, not with the next work.
  void contents() {
    if (device_.uploads_waiting_.load(std::memory_order_acquire)) uploads();
  }
  // The game's own textures stand ready for the vertex and fragment shaders: from here on for compute shaders too.
  // Outside a pass.
  void game_textures_for_compute();

 private:
  void use_buffer(IBuffer* buffer, VkPipelineStageFlags stages, VkAccessFlags access);
  void memory_barrier(VkPipelineStageFlags from, VkAccessFlags wrote, VkPipelineStageFlags to, VkAccessFlags access);
  bool barriers_wait() const { return !image_barriers_.empty() || memory_barrier_.dstAccessMask; }
  void flush_barriers();
  void level_barrier(ITexture* t, uint32_t level, uint32_t levels, const Usage& from, const Usage& to);
  void end_pass();
  bool begin_pass();
  void uploads();
  bool bind(VkPipelineBindPoint point);
  VkDescriptorSet write_set(IPipelineState& pipeline, uint64_t epoch);

  IRenderDevice& device_;
  VkCommandBuffer cmd_ = VK_NULL_HANDLE;
  std::function<void()> flush_;
  Watch watch_;
  struct Watched {
    Watched(const Watch& watch, const std::string& name, const VkViewport& over = {})
        : watch(watch), name(name), width(uint32_t(over.width)), height(uint32_t(-over.height)) {
      if (watch) watch(name.c_str(), width, height, true);
    }
    ~Watched() {
      if (watch) watch(name.c_str(), width, height, false);
    }
    const Watch& watch;
    const std::string& name;
    const uint32_t width, height;
  };

  std::vector<VkImageMemoryBarrier> image_barriers_;
  VkMemoryBarrier memory_barrier_{VK_STRUCTURE_TYPE_MEMORY_BARRIER};  // every buffer's
  VkPipelineStageFlags from_stages_ = 0, to_stages_ = 0;
  uint64_t batch_ = 1;

  // The targets.
  RefCntAutoPtr<ITextureView> colors_[kMaxRenderTargets];
  RefCntAutoPtr<ITextureView> depth_;
  uint32_t color_count_ = 0;
  uint32_t width_ = 0, height_ = 0;
  bool pass_open_ = false;
  uint32_t clear_mask_ = 0;  // a bit an attachment, the depth's bit kMaxRenderTargets
  VkClearValue clears_[kMaxRenderTargets + 1] = {};
  VkViewport viewport_{};
  VkRect2D scissor_{};
  bool dynamic_dirty_ = true;

  RefCntAutoPtr<IPipelineState> pipeline_;
  VkPipeline bound_pipeline_ = VK_NULL_HANDLE;

  // The things committed.
  RefCntAutoPtr<IPipelineState> committed_;  // the program they were committed for
  struct Bound {
    uint64_t view = 0, sampler = 0;
    VkDescriptorImageInfo image{};
    RefCntAutoPtr<IBuffer> buffer;
  };
  std::vector<Bound> bound_;
  bool sets_dirty_ = true;
  VkPipelineLayout bound_layout_ = VK_NULL_HANDLE;
  VkDescriptorSet bound_set_ = VK_NULL_HANDLE;
  std::vector<uint64_t> key_;
  std::vector<uint32_t> offsets_, bound_offsets_;
  std::vector<VkWriteDescriptorSet> writes_;
  std::vector<VkDescriptorImageInfo> image_infos_;
  std::vector<VkDescriptorBufferInfo> buffer_infos_;
};

}  // namespace bf::render::gfx
