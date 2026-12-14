// NativeXRenderer - guest textures: the SDK's TextureCache with DiligentCore textures (internal, D23).
//
// The SDK's TextureCache does what is backend-independent: texture keys from the fetch constants, the guest
// layout (tiling, packed mips, pitch), which memory to request, invalidation when the CPU writes the pages
// (through the guest memory mirror's watches), the LRU. This subclass gives it the host side, ported from
// the SDK's Vulkan backend:
//   - host formats: the D3D12 backend's table (DXGI-like formats are DiligentCore's), adjusted where
//     DiligentCore's Vulkan mapping differs from DXGI (see guest_textures.cpp);
//   - loading: the SDK's precompiled SPIR-V load shaders (untiling, endian swap, format conversion), run
//     as DiligentCore compute pipelines that read the guest memory mirror and write a scratch buffer, then
//     copied into the texture level by level.
// Textures that resolves wrote are not loaded: their host copies (targets.h) are bound instead. A texture
// made outdated whose guest data did not change is not loaded again (its data is hashed, D23).

#pragma once

#include <rex/graphics/pipeline/texture/cache.h>
#include <rex/graphics/xenos.h>

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>
#include <memory>
#include <vector>

#include <native_x_renderer/native_x_renderer.h>  // TextureUpscaleFn (D200)

#include "Buffer.h"
#include "DeviceContext.h"
#include "recorder.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"
#include "TextureView.h"

namespace native_x_renderer {

class GuestMemory;
class ResolvedTextures;

class GuestTextures final : public rex::graphics::TextureCache {
 public:
  GuestTextures(const rex::graphics::RegisterFile& registers, GuestMemory& memory, ResolvedTextures& resolved,
                Diligent::IRenderDevice* device, Recorder* recorder);
  ~GuestTextures() override;

  bool Initialize();

  // Before a draw binds its textures. The tracker does not report fetch constant writes one by one: the used
  // fetch constants whose contents differ from what this cache last saw are marked written (D83), as the SDK's
  // command processors mark those the guest writes, and only their bindings are computed again.
  void RequestTextures(uint32_t used_texture_mask) override;
  // Changes whenever a frame began (D83), and per fetch constant whenever its binding was computed again or reset:
  // what GetView, GetActiveTextureHostSwizzle and GetActiveTextureSwizzledSigns return may have changed.
  uint64_t generation() const { return generation_; }
  uint64_t generation(uint32_t fetch_constant) const { return generation_ + bindings_changed_[fetch_constant]; }

  // The view a texture binding of the translated shaders samples (2D array, 3D or cube), or nullptr when
  // the fetch constant has no loadable texture, or (`other_dimension` set) has a texture of another
  // dimension: the translator binds a stacked and a 3D texture for the same fetch and picks one at run
  // time, so one of the two bindings never matches. A signed binding (`is_signed`) gets the texture's bits
  // read as signed normalized values when its format has such a reading (D85).
  Diligent::ITextureView* GetView(uint32_t fetch_constant, rex::graphics::xenos::FetchOpDimension dimension,
                                  bool is_signed, bool& other_dimension);

  // D416: which of the game's textures the Christmas look knows a fetch constant's binding is (christmas_look.h's
  // XmasTexture), 0 for any other.
  // `loads` (D604): how many times the texture's data has been loaded so far (a recoloured copy made from an earlier
  // load is made again).
  uint8_t ChristmasKind(uint32_t fetch_constant, uint32_t* loads = nullptr);
  uint64_t ChristmasKey(uint32_t fetch_constant, uint32_t* format, uint32_t* width, uint32_t* height);  // (D422 tests)

  // Once per frame: `frame` is the frame starting, `completed_frame` the last one the GPU finished (the
  // SDK's LRU destroys textures only after their last use completed).
  void BeginFrame(uint64_t frame, uint64_t completed_frame);

  // Since the start, for the log.
  struct Stats {
    uint64_t loads = 0, loaded_bytes = 0;
    uint64_t textures = 0, host_bytes = 0;  // host textures alive now, and their size
    uint64_t unchanged = 0;    // loads skipped: the guest data had not changed
    uint64_t hd_textures = 0, hd_bytes = 0;  // D149: HD textures made, their data
    uint64_t unsupported = 0;  // textures not created: no host format or load shader
  };
  const Stats& stats() const { return stats_; }

 protected:
  uint32_t GetHostFormatSwizzle(TextureKey key) const override;
  uint32_t GetMaxHostTextureWidthHeight(rex::graphics::xenos::DataDimension dimension) const override;
  uint32_t GetMaxHostTextureDepthOrArraySize(rex::graphics::xenos::DataDimension dimension) const override;
  std::unique_ptr<Texture> CreateTexture(TextureKey key) override;
  bool LoadHostTextureDataFromResidentMemory(Texture& texture, bool load_base, bool load_mips) override;
  void UpdateHostTextureBindings(uint32_t fetch_constant_mask) override;

 private:
  // v0.10's hook, which v0.11 dropped: called first by LoadHostTextureDataFromResidentMemory.
  bool TryLoadTextureDataFromResolveCache(Texture& texture, bool load_base, bool load_mips);

 protected:

 private:
  struct HostFormat {
    Diligent::TEXTURE_FORMAT format;
    LoadShaderIndex load_shader;
    bool block_compressed;  // the host keeps the guest's blocks
    uint32_t swizzle;       // guest components to host components
    // The same bits read as signed, for the translated shaders' signed bindings (D85); unknown when the format
    // has no such reading on the host.
    Diligent::TEXTURE_FORMAT signed_format = Diligent::TEX_FORMAT_UNKNOWN;
  };
  static const HostFormat kHostFormats[64];
  const HostFormat& GetHostFormat(TextureKey key) const;

  class HostTexture;
  bool LoadFromMemory(HostTexture& texture, bool load_base, bool load_mips);
  // D142, D160: the game's patcher over a texture whose base level is loaded (`again`: offered again, its data the
  // same); the textures it took are kept in `patched_` for RepatchTextures.
  void Patch(HostTexture& texture, bool again);
  // The HD pack's (or the upscaler's) picture of a patched texture, patched at its size. `picture`: a hash of the
  // patcher's picture at the game's size (with the texture's content it names the HD picture exactly), 0 none.
  void PatchHd(HostTexture& texture, bool again, uint64_t picture);
  // 27 Nov 2026 (a match's log: the button prompts switching between on foot and seated made 4 HD atlases again each
  // time, about 78 ms on this thread, 55 of 64 the same picture as before): the patched HD pictures kept by `picture`
  // and content, so a picture seen before is put back at once. At most kHdCacheEntries, the least recently used out.
  struct CachedHd {
    Diligent::RefCntAutoPtr<Diligent::ITexture> texture;
    bool own = false;
    uint64_t used = 0;
  };
  static constexpr size_t kHdCacheEntries = 32;
  std::unordered_map<uint64_t, CachedHd> hd_patch_cache_;
  uint64_t hd_cache_clock_ = 0;
  void KeepHd(uint64_t key, Diligent::RefCntAutoPtr<Diligent::ITexture> texture, bool own);  // into the cache, LRU out
  std::unordered_set<HostTexture*> patched_;
  uint32_t repatched_ = 0;  // the RepatchTextures count last served
  // PrepareTexturePictures (29 Nov 2026): the HD pictures of the patcher's other states, drawn on a worker from a copy
  // of each texture's guest data and put in the cache above on this thread (their upload), one at a time.
  struct PrepareJob {
    uint32_t width = 0, height = 0, address = 0;
    size_t hashed = 0;           // the bytes of `guest` its content key is of (PatchHd's)
    std::vector<uint8_t> guest;  // its guest data when it was asked for: the worker never reads guest memory
  };
  struct PreparedHd {
    uint64_t key = 0, content = 0;  // the cache's key; the content key (as PatchHd's log names it)
    uint32_t width = 0, height = 0, address = 0, variant = 0;  // the game's texture's size and address
    uint32_t hd_width = 0, hd_height = 0;                      // the HD picture's
    bool own = false;                                          // the upscaler's (else the pack's)
    std::vector<std::vector<uint8_t>> chain;                   // the HD picture's levels, RGBA
  };
  void ServePrepared();  // RequestTextures: a made picture uploaded, the worker started for what is new
  void MakePrepared(std::vector<PrepareJob> jobs, std::vector<uint32_t> variants, std::unordered_set<uint64_t> known);
  std::thread prepare_thread_;
  std::atomic<bool> prepare_busy_{false};
  std::mutex prepared_mutex_;
  std::vector<PreparedHd> prepared_;              // made, to be uploaded (prepared_mutex_)
  std::atomic<bool> prepared_waiting_{false};     // `prepared_` holds one (read at each draw without the lock)
  std::unordered_set<HostTexture*> prepare_new_;  // taken by the patcher at a load since the worker last started
  uint32_t prepare_generation_ = 0;               // the PrepareTexturePictures list last served
  std::chrono::steady_clock::time_point prepared_upload_at_{};
  std::chrono::steady_clock::time_point patched_at_{};  // the patcher's last texture taken at a load
  // D149: the HD pack's texture for a game texture's current data, or null.
  Diligent::ITextureView* HdView(HostTexture& texture);
  Diligent::ITextureView* Upscaled(HostTexture& texture, TextureUpscaleFn upscale);  // D200
  Diligent::ITextureView* UpscaledImage(HostTexture& texture, TextureUpscaleImageFn upscale);  // D200
  std::unordered_map<uint64_t, Diligent::RefCntAutoPtr<Diligent::ITexture>> hd_textures_;
  // win-0486 (30 Nov 2026, native_x_renderer_upscale_async): the upscaler's enlarging (D200: the sharper fonts, icons
  // and atlases, tens of milliseconds each) on a worker of its own, from a copy of the texture's guest data; the
  // renderer's thread takes a finished one at a later draw and makes its texture (the upload) there.
  struct UpscaleJob {
    enum Kind : uint8_t { kFont, kImage, kRgba } kind = kFont;
    uint64_t key = 0;
    uint32_t width = 0, height = 0, format = 0;
    bool tiled = false;
    std::vector<uint8_t> guest;  // the worker never reads guest memory
  };
  struct UpscaleResult {
    bool ok = false;
    uint32_t scale = 0;
    std::vector<uint8_t> pixels;
  };
  bool UpscaleAsync() const;
  // A finished enlargement for `key` (taken out), false while it is not there; QueueUpscale starts one once.
  bool TakeUpscale(uint64_t key, UpscaleResult& out);
  void QueueUpscale(UpscaleJob job);
  void UpscaleWorker();
  void ServeUpscales();  // RequestTextures: the patcher's atlases offered again once their enlargements are done
  std::thread upscale_thread_;
  std::mutex upscale_mutex_;
  std::condition_variable upscale_cv_;
  std::vector<UpscaleJob> upscale_jobs_;                        // upscale_mutex_
  std::unordered_map<uint64_t, UpscaleResult> upscale_done_;    // upscale_mutex_
  bool upscale_stop_ = false, upscale_working_ = false;         // upscale_mutex_
  std::unordered_set<uint64_t> upscale_queued_;                 // the renderer's thread's: asked for, not taken yet
  std::atomic<uint32_t> upscale_generation_{0};                 // enlargements finished so far
  uint32_t upscale_patched_waiting_ = 0;                        // patched atlases left without their copy for now

  struct LoadPipeline {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
    Diligent::IShaderResourceVariable* dest = nullptr;
    Diligent::IShaderResourceVariable* source = nullptr;
    Diligent::IShaderResourceVariable* constants = nullptr;
  };

  GuestMemory& memory_;
  ResolvedTextures& resolved_;
  Diligent::IRenderDevice* device_;
  Recorder* recorder_;
  std::array<LoadPipeline, kLoadShaderCount> load_pipelines_;
  // The load shaders' output, copied into the textures: one buffer for every load, grown as a texture needs (D108).
  Diligent::RefCntAutoPtr<Diligent::IBuffer> scratch_;
  uint64_t scratch_size_ = 0;
  bool block_compression_ = false;  // the device has the BC formats
  // The fetch constants as RequestTextures last saw them, for the ones in `seen_mask_` (D83).
  std::array<std::array<uint32_t, 6>, 32> seen_{};
  uint32_t seen_mask_ = 0;
  uint64_t generation_ = 1;
  std::array<uint64_t, 32> bindings_changed_{};
  Stats stats_;
};

}  // namespace native_x_renderer
