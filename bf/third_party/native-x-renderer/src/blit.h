// NativeXRenderer - copies between host textures with small utility pipelines (internal).
//
// Resolves copy a host render target into a host texture, with what the guest's copy does on the way:
// MSAA samples averaged or one sample taken, red and blue swapped, an exponent bias, depth into a color
// texture. From a target at the reduced scale (D49) they also scale: color filtered, depth nearest. The
// upscaled view's depth target is brought to the render scale by a copy into a depth target. Presenting
// maps the front buffer through the guest's gamma ramp (gamma.h), then scales it into the swap chain. All
// of them are one triangle that covers the destination rectangle, with a pixel shader that reads the
// source.

#pragma once

#include <cstdint>
#include <map>
#include <tuple>
#include <vector>

#include "Buffer.h"
#include "DeviceContext.h"
#include "Fence.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "TextureView.h"

namespace native_x_renderer {

struct BlitRect {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
};

struct BlitOptions {
  uint32_t samples = 1;    // of the source
  int32_t sample = -1;     // MSAA: the sample to take, -1 = the average
  bool swap_red_blue = false;
  float scale = 1.0f;      // the guest's exponent bias, as a factor
  // The source is a 2_10_10_10_FLOAT render target, kept in a wider host format: its values are brought to
  // what the guest's format holds before the copy, RGB within the 7e3 range (0 to 31.875) and alpha within
  // 0 to 1 at its 2 bits, as the EDRAM stores them.
  bool float_7e3 = false;
  // The source is a 16-bit fixed-point render target (k_16_16, k_16_16_16_16), kept as half floats (D130): its values
  // are brought to what the guest's format holds, -32 to 32 with NaN as 0, before the copy (D139: half floats hold
  // what the Xenos saturates, and heavy additive overdraw, BF's smoke and fire in its half resolution particles, ran
  // past 32 and on to inf and NaN, very bright and flickering, and stayed in the reused target).
  bool fixed16 = false;
  // kColorScaled, kColorGamma: a guest texture swizzle (3 bits per component,
  // XE_GPU_TEXTURE_SWIZZLE_*), the default being RGBA.
  uint32_t swizzle = 0 | 1 << 3 | 2 << 6 | 3 << 9;
  // kColorGamma: the ramp texture (gamma.h), and which of its ramps to apply.
  Diligent::ITextureView* ramp = nullptr;
  bool gamma_pwl = false;
  // kDepthStencilPacked: the stencil view of the depth target, and whether its depth is float24 (20e4,
  // D24FS8) rather than unorm24; kPackedToDepth: whether the words' depth is.
  Diligent::ITextureView* stencil = nullptr;
  bool depth_float24 = false;
  // kColorDelta: what the source is compared with.
  Diligent::ITextureView* before = nullptr;
  // kPackedToDepth: the source's host pixels per guest pixel across. In the EDRAM a depth surface's tiles (80
  // samples wide) have their 40-sample halves swapped from a color surface's: each source pixel is taken from the
  // other half of its tile (D113).
  float tile_scale_x = 1.0f;
};

class Blitter {
 public:
  using Rect = BlitRect;
  using Options = BlitOptions;

  enum class Source : uint8_t {
    kColor,         // sampler2D, read texel by texel
    kColorMsaa,     // sampler2DMS: average the samples, or take one
    kDepth,         // a depth texture, written as the red channel
    kDepthMsaa,
    kColorScaled,   // sampler2D, filtered: presenting, and resolves from a target at another scale
    kColorGamma,    // sampler2D, read texel by texel through the guest's gamma ramp
    kDepthScaled,   // a depth texture to another size, nearest, written as the red channel
    kDepthToDepth,  // a depth texture to another size, nearest, into a depth target (its view): D49
    // sampler2D twice: the source less `before`, texel by texel, added to the target (host MSAA: a change made to a
    // target's one-sample texture, into every sample of its twin).
    kColorDelta,
    kDepthMsaaToDepth,  // sampler2DMS: one sample of a multisampled depth texture into a depth target, texel by texel
    // A depth texture and its stencil, texel by texel, as the 32-bit words a resolve into a k_24_8 texture
    // writes to memory, in an RGBA8 target: R the stencil, G, B, A the depth's 24 bits, low first (D64).
    kDepthStencilPacked,
    // The other way: such words in an RGBA8 texture, to another size, nearest, their depth into a depth target
    // (its view); the stencil is not written (D113).
    kPackedToDepth,
    // No source: a rectangle of a color target, or of a depth-stencil target, filled with a value (Fill*; D80).
    kFillColor,
    kFillDepthStencil,
  };

  bool Initialize(Diligent::IRenderDevice* device);

  // Copies `from` (texels of the source) to `to` (texels of the target, same size unless the source is
  // kColorScaled, kDepthScaled, kDepthToDepth or kPackedToDepth).
  void Copy(Diligent::IDeviceContext* context, Diligent::ITextureView* source, Source kind, const Rect& from,
            Diligent::ITextureView* target, const Rect& to, const Options& options = {});

  // A clear of a rectangle (texels of the target), which DiligentCore's clears do not take (D80): a color target's
  // render target view filled with `color`; a depth-stencil view's depth and/or stencil with `depth`, `stencil`.
  void FillColor(Diligent::IDeviceContext* context, Diligent::ITextureView* target, const Rect& to,
                 const float color[4]);
  void FillDepthStencil(Diligent::IDeviceContext* context, Diligent::ITextureView* target, const Rect& to,
                        bool write_depth, float depth, bool write_stencil, uint8_t stencil);

  // D140: a resolved texture's texels written into the guest memory mirror at its guest address, as the guest's
  // resolve writes them to memory: the guest's layout (linear rows, or the Xenos 2D tiling), its endianness, each
  // guest texel taken from the middle of its host texels. For memory a game reads as vertex data (Battlefield 1943's
  // particle lighting, a 256x32 k_32_32_32_32_FLOAT resolve its particles fetch as one float per vertex). Formats
  // whose components are whole 32-bit words: k_32_FLOAT, k_32_32_FLOAT, k_32_32_32_32_FLOAT; false for others.
  struct MirrorWrite {
    uint32_t address = 0;            // guest physical address, bytes
    uint32_t width = 0, height = 0;  // guest texels
    uint32_t pitch = 0;              // the fetch constant's row pitch, texels
    uint32_t guest_format = 0;       // xenos::TextureFormat
    bool tiled = false;
    uint32_t endian = 0;             // xenos::Endian: 0 none, 1 8in16, 2 8in32, 3 16in32
    float scale_x = 1.0f, scale_y = 1.0f;  // host texels per guest texel
    uint32_t slice = 0;
  };
  bool WriteToMirror(Diligent::IDeviceContext* context, Diligent::ITextureView* source_array,
                     Diligent::IBuffer* mirror, Diligent::IBufferView* mirror_uav, const MirrorWrite& write);

  // D430: a resolved texture's texels in the guest's layout, as the guest's resolve writes them to memory, read back to
  // the CPU: `bytes` bytes from the texture's start (`write.address` unused) into `out`. k_8_8_8_8 only (the texture
  // holds what the copy wrote, its red and blue swap and exponent bias done: packed red in the low byte, then the
  // endian), for memory a game reads on the CPU (Battlefield 1943's undergrowth cell masks). Waits for the GPU. False
  // for another format, or when the pass or its buffers could not be made.
  bool ReadBack(Diligent::IDeviceContext* context, Diligent::ITextureView* source_array, const MirrorWrite& write,
                uint32_t bytes, uint8_t* out);
  // Hotfix 0.4.8.11: the same without waiting for the GPU (which drained every frame queued before it, 30 to 100 ms in
  // the Christmas storm): the copy queued into a staging buffer of its own and the GPU started on it; the fence value
  // it is done at (0: could not, read back as above). ReadBackTake copies it out once ReadBackDone (or after
  // ReadBackWait), on the context's thread.
  uint64_t ReadBackStart(Diligent::IDeviceContext* context, Diligent::ITextureView* source_array, const MirrorWrite& write,
                         uint32_t bytes, uint32_t* slot);
  bool ReadBackDone(uint64_t value) const;
  void ReadBackWait(uint64_t value);
  bool ReadBackTake(Diligent::IDeviceContext* context, uint32_t slot, uint32_t bytes, uint8_t* out);

 private:
  struct Pipeline {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  // variant: kFillDepthStencil's writes, bit 0 the depth, bit 1 the stencil. samples: the target's (a multisampled
  // target has every sample of a pixel written alike).
  Pipeline* GetPipeline(Source kind, Diligent::TEXTURE_FORMAT target_format, uint8_t variant = 0, uint8_t samples = 1);
  void Draw(Diligent::IDeviceContext* context, Pipeline* pipeline, Diligent::ITextureView* target, bool depth_target,
            const Rect& to);

  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShader> vertex_shader_;
  std::map<Source, Diligent::RefCntAutoPtr<Diligent::IShader>> pixel_shaders_;
  std::map<std::tuple<Source, Diligent::TEXTURE_FORMAT, uint8_t>, Pipeline> pipelines_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  // D140's compute pass, made on first use.
  Pipeline mirror_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> mirror_constants_;
  bool mirror_tried_ = false;
  // D430's pass, made on first use, and its buffers (grown to the largest read back): the packed words, their copy the
  // CPU reads.
  Pipeline read_back_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> read_back_constants_, read_back_words_, read_back_cpu_;
  Diligent::IBufferView* read_back_uav_ = nullptr;
  uint32_t read_back_size_ = 0;
  bool read_back_tried_ = false;
  bool ReadBackEncode(Diligent::IDeviceContext* context, Diligent::ITextureView* source_array, const MirrorWrite& write,
                      uint32_t bytes, Diligent::IBuffer* into);
  struct ReadBackSlot {
    Diligent::RefCntAutoPtr<Diligent::IBuffer> cpu;
    uint32_t size = 0;
    bool busy = false;
  };
  std::vector<ReadBackSlot> read_back_slots_;
  Diligent::RefCntAutoPtr<Diligent::IFence> read_back_fence_;
  uint64_t read_back_value_ = 0;
};

}  // namespace native_x_renderer
