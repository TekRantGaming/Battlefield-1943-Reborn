// NativeXRenderer - guest shaders, translated to SPIR-V by the SDK and loaded as DiligentCore shaders (internal).
//
// A guest shader is its microcode, as the last IM_LOAD before a draw gave it to the GPU (state.h). It is
// identified by a hash of the microcode, analyzed once (the SDK's Shader::AnalyzeUcode), and translated
// once per modification: the bits the draw state adds to the microcode (host vertex shader type,
// interpolators, user clip planes, depth mode...), which the SDK's SpirvShaderTranslator turns into
// different SPIR-V. The SPIR-V's resources are bound by name (draw.cpp).
//
// Analysis happens on the render thread, when a draw first uses the microcode: it is quick, and the draw
// needs its results to choose the modification. Translation and the DiligentCore shader are made on
// worker threads, each with its own translator (D34): a draw whose shader is not ready yet is skipped, as
// one whose pipeline is still compiling (D28).

#pragma once

#include <rex/graphics/pipeline/shader/spirv.h>
#include <rex/graphics/pipeline/shader/spirv_translator.h>
#include <rex/string/text.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Shader.h"
#include "internal.h"
#include "scale.h"

namespace native_x_renderer {

class PipelineStorage;

class ShaderCache {
 public:
  ShaderCache();
  ~ShaderCache();

  // `scale`: the render scale the translated shaders revert (D37).
  bool Initialize(Diligent::IRenderDevice* device, const RenderScale& scale);
  // D197: the shadow map's fetch constant whose compares get soft shadows (SpirvShaderTranslator::
  // SetSoftShadowFetchConstant), before Initialize. UINT32_MAX: none.
  void SetSoftShadowFetchConstant(uint32_t fetch_constant) { soft_shadow_fetch_constant_ = fetch_constant; }

  // The render thread's translator, for the default modifications (it translates nothing).
  rex::graphics::SpirvShaderTranslator& translator() { return *translator_; }
  const rex::graphics::SpirvShaderTranslator::Features& features() const { return features_; }

  // The guest shader with this microcode (big-endian dwords, as in guest memory), analyzed. Created on
  // first use. nullptr if the SDK could not analyze it (logged once); `new_failure` (optional) is set when
  // that happened in this call.
  rex::graphics::SpirvShader* Get(rex::graphics::xenos::ShaderType type, const uint32_t* ucode, uint32_t dwords,
                                  bool* new_failure = nullptr);
  // The same, with the microcode's XXH3 already known (the state tracker hashes a program once per load; the
  // draws then skip it, D68).
  rex::graphics::SpirvShader* Get(rex::graphics::xenos::ShaderType type, const uint32_t* ucode, uint32_t dwords,
                                  uint64_t hash, bool* new_failure);

  // The host shader of one translation of a guest shader. The first call queues the translation for a
  // worker thread. nullptr with `pending` set until the worker finished; nullptr without it if the
  // translation or the shader creation failed (logged once).
  Diligent::IShader* GetHostShader(rex::graphics::SpirvShader& shader, uint64_t modification, bool& pending);
  // The motion vertex shader of a translation whose host shader is ready (spirv::MakeMotionVertexShader,
  // D48), made on a worker thread the same way. Its motion outputs are at these locations. D908: 24 and 25, not 30
  // and 31: a vertex shader's outputs may have 128 components in all, its built-ins (the position, the point size,
  // any clip distances) among them, and location 31 took the sum to 133 (validation, VUID-RuntimeSpirv-Location-06272):
  // undefined on drivers that keep to the limit, the objects' own motion lost or read from another output. The
  // translator's interpolators are 0 to 16; a shader that uses these anyway gets no motion shader (as before).
  static constexpr uint32_t kMotionPreviousLocation = 24, kMotionCurrentLocation = 25;
  Diligent::IShader* GetMotionShader(rex::graphics::SpirvShader& shader, uint64_t modification, bool& pending);
  // D419 (the Christmas event): the snow pixel shader of a translation whose host shader is ready
  // (spirv::MakeSnowPixelShader: the particles' colour made a cold white of their own light), made on a worker thread
  // the same way.
  Diligent::IShader* GetSnowShader(rex::graphics::SpirvShader& shader, uint64_t modification, bool& pending);
  // D533: the grass's pixel shader with its tint (the textures of `fetch_constant`) taken toward a neutral by the system
  // constants' soft_shadow[3] (spirv::MakeTintPixelShader), made on a worker thread the same way.
  Diligent::IShader* GetTintShader(rex::graphics::SpirvShader& shader, uint64_t modification, uint32_t fetch_constant,
                                   bool& pending);

  // An analyzed shader already in the cache, nullptr if not (or if its analysis failed).
  rex::graphics::SpirvShader* Find(rex::graphics::xenos::ShaderType type, uint64_t hash) const;
  // New shaders are recorded there (D42).
  void SetStorage(PipelineStorage* storage) { storage_ = storage; }

  size_t count() const { return shaders_.size(); }
  size_t translation_count() const { return host_shaders_.size(); }

  // Analyses (render thread), and translations with their DiligentCore shaders (worker threads), since
  // the last call.
  struct Times {
    internal::CreationTime analysis, translation;
  };
  Times TakeTimes();

 private:
  enum : uint32_t { kPending, kReady, kFailed };
  struct HostShader {
    std::atomic<uint32_t> state{kPending};
    Diligent::RefCntAutoPtr<Diligent::IShader> shader;  // written by the worker before state
  };
  struct Job {
    rex::graphics::Shader::Translation* translation;
    HostShader* host;
    bool motion;  // the motion vertex shader of a translation already made
    bool snow = false;  // D419: the snow pixel shader of a translation already made
    bool tint = false;  // D533: the tint pixel shader of a translation already made, of this fetch constant
    uint32_t tint_fetch = 0;
  };

  void Worker();
  uint32_t soft_shadow_fetch_constant_ = UINT32_MAX;
  void Translate(rex::graphics::SpirvShaderTranslator& translator, const Job& job);
  void MakeMotionShader(const Job& job);
  void MakeSnowShader(const Job& job);
  void MakeTintShader(const Job& job);

  Diligent::IRenderDevice* device_ = nullptr;
  rex::graphics::SpirvShaderTranslator::Features features_;
  RenderScale scale_;
  PipelineStorage* storage_ = nullptr;
  std::unique_ptr<rex::graphics::SpirvShaderTranslator> translator_;
  rex::string::StringBuffer disassembly_buffer_;
  // nullptr for a shader the analysis failed on. Render thread only; a worker reads only the analysis of
  // the shader its translation belongs to, which no longer changes.
  std::map<std::pair<uint64_t, uint32_t>, std::unique_ptr<rex::graphics::SpirvShader>> shaders_;
  // By translation. Render thread only; a worker writes the HostShader of its job.
  std::unordered_map<const rex::graphics::Shader::Translation*, std::unique_ptr<HostShader>> host_shaders_;
  std::unordered_map<const rex::graphics::Shader::Translation*, std::unique_ptr<HostShader>> motion_shaders_;
  std::unordered_map<const rex::graphics::Shader::Translation*, std::unique_ptr<HostShader>> snow_shaders_;
  std::unordered_map<const rex::graphics::Shader::Translation*, std::unique_ptr<HostShader>> tint_shaders_;  // D533

  // The workers. The destructor takes no lock (at process exit a worker may have been terminated holding
  // one): workers wake up on their own to see `shutdown_`.
  std::vector<std::thread> workers_;
  std::mutex jobs_mutex_;
  std::condition_variable jobs_cv_;
  std::deque<Job> jobs_;
  std::atomic<bool> shutdown_{false};

  std::mutex times_mutex_;
  Times times_;
};

}  // namespace native_x_renderer
