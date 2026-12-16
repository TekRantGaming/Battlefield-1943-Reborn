// NativeXRenderer - see shaders.h.

#include "shaders.h"

#include "device.h"
#include "cpu_cores.h"
#include "diag.h"

#include "spirv_patch.h"
#include "storage.h"

#include <fstream>
#include <filesystem>
#include <rex/logging.h>
#include <rex/system/interfaces/graphics.h>

#include "gpu/xenos/xenos_settings.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <xxhash.h>

namespace native_x_renderer {

using namespace Diligent;
namespace rg = rex::graphics;
bool QuadPredication(uint64_t pixel_shader_hash);  // draw.cpp (D264)

namespace {

// Where the SDK's analysis dumps the microcode: the bfnative driver's gpu.xenos dump_shaders, empty for no dump.
std::string DumpShadersPath() {
  auto* graphics = rex::system::bfnative_graphics();
  const rex::gpu::XenosSettings* settings = graphics ? graphics->xenos_settings() : nullptr;
  return settings ? std::string(settings->dump_shaders.Get()) : std::string();
}

// The SDK's analysis throws on some invalid microcode and dereferences null on other (a texture fetch
// whose filter has no name): the access violation becomes a failure here, like the exceptions (which
// the filter lets through to the caller's catch).
bool AnalyzeProtected(rg::Shader& shader, rex::string::StringBuffer& disassembly) {
#ifdef _WIN32
  __try {
    shader.AnalyzeUcode(disassembly, DumpShadersPath());
    return true;
  } __except (_exception_code() == 0xC0000005u ? 1 /* EXCEPTION_EXECUTE_HANDLER */
                                                : 0 /* EXCEPTION_CONTINUE_SEARCH */) {
    return false;
  }
#else
  shader.AnalyzeUcode(disassembly, DumpShadersPath());
  return true;
#endif
}

}  // namespace

ShaderCache::ShaderCache() = default;

ShaderCache::~ShaderCache() {
  shutdown_.store(true, std::memory_order_release);
  jobs_cv_.notify_all();
  for (std::thread& worker : workers_) {
    if (worker.joinable()) worker.join();
  }
}

bool ShaderCache::Initialize(IRenderDevice* device, const RenderScale& scale) {
  device_ = device;
  scale_ = scale;
  // What the device created by device.cpp has. DiligentCore enables no cull distances (clip distances: below) nor
  // sample rate shading, and NativeXRenderer sets texture swizzles in the shader (system constants) rather
  // than in image views. Memory export (vertex and pixel stores) is not used by POTCAWE; off for now.
  features_ = rg::SpirvShaderTranslator::Features(false);
  const auto& info = device->GetDeviceInfo();
  if (info.APIVersion >= Version{1, 2}) {
    features_.spirv_version = spv::Spv_1_5;
  } else if (info.APIVersion >= Version{1, 1}) {
    features_.spirv_version = spv::Spv_1_3;
  }
  // One binding for the whole 512 MB where the device allows it; else the translator's 2 or 4 (the mirror's views:
  // GuestMemory::SetBindingCount, DrawPath::Initialize).
  const uint32_t range = MaxStorageBufferRange(device);
  features_.max_storage_buffer_range = range >= 512u * 1024 * 1024 ? UINT32_MAX : range;
  features_.full_draw_index_uint32 = true;
  features_.image_view_format_swizzle = false;
  // Clip distances, for the vertex shaders' bad positions (Modification::vertex::nan_clip, DrawPath; 0.4.8.6):
  // diligent_patches/0013 enables the feature where the device has it.
  features_.clip_distance = ClipDistanceSupported(device);
  // D404 (rendering plan stage 3 B2): the driver asked to keep NaN and infinity intact, so the bad position test and
  // the game's own NaN handling see them as the shader computed them (SPIR-V 1.5 here: float controls are core).
  // NXR_FLOAT_PRESERVE=0 leaves it off (an A/B aid).
  {
    const char* v = std::getenv("NXR_FLOAT_PRESERVE");
    features_.signed_zero_inf_nan_preserve_float32 =
        features_.spirv_version >= spv::Spv_1_5 && FloatPreserveSupported(device) && !(v && *v == '0');
  }
  translator_ = std::make_unique<rg::SpirvShaderTranslator>(features_, true, true, false);
  translator_->SetFractionalResolutionScale(scale_.x, scale_.y);
  translator_->SetSoftShadowFetchConstant(soft_shadow_fetch_constant_);
  // NXR_NAN_CLIP_LARGEST=<value> (a diagnosis aid, D256): the largest coordinate a good vertex position may have.
  if (const char* v = std::getenv("NXR_NAN_CLIP_LARGEST"); v && *v) translator_->SetNanClipLargest(float(std::atof(v)));
  // NXR_INDEX_CLAMP=0 (an A/B aid, D405): relative constant and register indices as the game gives them.
  // NXR_ADDR_MASK=0 (an A/B aid, D410): shared memory addresses unmasked in the one-binding case. Each A/B switch that
  // is on is said in the log, so a run's switches can be checked from its log alone.
  {
    const char* clamp = std::getenv("NXR_INDEX_CLAMP");
    const char* mask = std::getenv("NXR_ADDR_MASK");
    const char* preserve = std::getenv("NXR_FLOAT_PRESERVE");
    const bool clamp_off = clamp && *clamp == '0', mask_off = mask && *mask == '0',
               preserve_off = preserve && *preserve == '0';
    if (clamp_off) translator_->SetRelativeIndexClamp(false);
    if (mask_off) translator_->SetSharedMemoryAddressMask(false);
    if (clamp_off || mask_off || preserve_off)
      REXLOG_WARN("[native_x_renderer] A/B switches: {}{}{}(a diagnosis run, not for play)",
                  clamp_off ? "relative index clamp off (D405), " : "",
                  mask_off ? "shared memory address mask off (D410), " : "",
                  preserve_off ? "float preserve off (D404), " : "");
  }
#if defined(__APPLE__)
  // MoltenVK's MSL makes each NoContraction operation an un-inlined call, which Apple GPUs spill registers around
  // (the M1 Air at 720p: 19.5 FPS with, 90 without); positions stay invariant (SetNoContraction).
  translator_->SetNoContraction(false);
#endif
  // Two workers: a level load translates about a hundred shaders at up to 2.7 ms each, and the game's
  // threads and DiligentCore's pipeline compilation threads (D28) need the cores at the same time. With 16 threads
  // or more, four (D128: Battlefield 1943 translates hundreds at a spawn).
  // win-0486: the processors this process may run on, not the whole PC's (the same number when nothing limits it).
  const unsigned threads = AvailableProcessors();
  unsigned worker_count = threads >= 16 ? 4 : threads >= 4 ? 2 : 1;
  for (unsigned i = 0; i < worker_count; ++i) workers_.emplace_back([this] { Worker(); });
  return true;
}

ShaderCache::Times ShaderCache::TakeTimes() {
  std::lock_guard<std::mutex> lock(times_mutex_);
  Times times = times_;
  times_ = {};
  return times;
}

rg::SpirvShader* ShaderCache::Get(rg::xenos::ShaderType type, const uint32_t* ucode, uint32_t dwords,
                                  bool* new_failure) {
  return Get(type, ucode, dwords, XXH3_64bits(ucode, size_t(dwords) * sizeof(uint32_t)), new_failure);
}

rg::SpirvShader* ShaderCache::Get(rg::xenos::ShaderType type, const uint32_t* ucode, uint32_t dwords, uint64_t hash,
                                  bool* new_failure) {
  if (new_failure) *new_failure = false;
  auto key = std::make_pair(hash, uint32_t(type));
  auto it = shaders_.find(key);
  if (it != shaders_.end()) return it->second.get();
  auto start = std::chrono::steady_clock::now();
  auto shader = std::make_unique<rg::SpirvShader>(type, hash, ucode, dwords);
  std::string error;
  try {
    if (!AnalyzeProtected(*shader, disassembly_buffer_)) error = "access violation";
  } catch (const std::exception& e) {
    // The SDK's disassembly throws on what it cannot name (an unknown vertex format, for one).
    error = e.what();
  }
  if (!error.empty()) {
    REXLOG_ERROR("[native_x_renderer] {} shader {:016X} ({} dwords): analysis failed: {}",
                 type == rg::xenos::ShaderType::kVertex ? "vertex" : "pixel", hash, dwords, error);
    diag::NoteShaderFailure();
    disassembly_buffer_.Reset();
    shader.reset();
    if (new_failure) *new_failure = true;
  }
  {
    std::lock_guard<std::mutex> lock(times_mutex_);
    times_.analysis.Add(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }
  if (shader && storage_) storage_->AddShader(uint8_t(type), hash, ucode, dwords);
  return shaders_.emplace(key, std::move(shader)).first->second.get();
}

rg::SpirvShader* ShaderCache::Find(rg::xenos::ShaderType type, uint64_t hash) const {
  auto it = shaders_.find(std::make_pair(hash, uint32_t(type)));
  return it != shaders_.end() ? it->second.get() : nullptr;
}

IShader* ShaderCache::GetHostShader(rg::SpirvShader& shader, uint64_t modification, bool& pending) {
  rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
  auto it = host_shaders_.find(translation);
  if (it == host_shaders_.end()) {
    // New: to a worker. The translation's shader is analyzed and stays as it is; the queue's lock makes
    // the analysis visible to the worker.
    it = host_shaders_.emplace(translation, std::make_unique<HostShader>()).first;
    if (storage_) storage_->AddTranslation(uint8_t(shader.GetType()), shader.GetUcodeDataHash(), modification);
    {
      std::lock_guard<std::mutex> lock(jobs_mutex_);
      jobs_.push_back({translation, it->second.get(), false});
    }
    jobs_cv_.notify_one();
  }
  uint32_t state = it->second->state.load(std::memory_order_acquire);
  pending = state == kPending;
  return state == kReady ? it->second->shader.RawPtr() : nullptr;
}

IShader* ShaderCache::GetMotionShader(rg::SpirvShader& shader, uint64_t modification, bool& pending) {
  pending = false;
  rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
  auto host = host_shaders_.find(translation);
  if (host == host_shaders_.end() || host->second->state.load(std::memory_order_acquire) != kReady) return nullptr;
  auto it = motion_shaders_.find(translation);
  if (it == motion_shaders_.end()) {
    // The translation is finished (its host shader is ready): the worker only reads its SPIR-V.
    it = motion_shaders_.emplace(translation, std::make_unique<HostShader>()).first;
    {
      std::lock_guard<std::mutex> lock(jobs_mutex_);
      jobs_.push_back({translation, it->second.get(), true});
    }
    jobs_cv_.notify_one();
  }
  uint32_t state = it->second->state.load(std::memory_order_acquire);
  pending = state == kPending;
  return state == kReady ? it->second->shader.RawPtr() : nullptr;
}

IShader* ShaderCache::GetSnowShader(rg::SpirvShader& shader, uint64_t modification, bool& pending) {
  pending = false;
  rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
  auto host = host_shaders_.find(translation);
  if (host == host_shaders_.end() || host->second->state.load(std::memory_order_acquire) != kReady) return nullptr;
  auto& map = snow_shaders_;
  auto it = map.find(translation);
  if (it == map.end()) {
    it = map.emplace(translation, std::make_unique<HostShader>()).first;
    {
      std::lock_guard<std::mutex> lock(jobs_mutex_);
      Job job{translation, it->second.get(), false};
      job.snow = true;
      jobs_.push_back(job);
    }
    jobs_cv_.notify_one();
  }
  uint32_t state = it->second->state.load(std::memory_order_acquire);
  pending = state == kPending;
  return state == kReady ? it->second->shader.RawPtr() : nullptr;
}

IShader* ShaderCache::GetTintShader(rg::SpirvShader& shader, uint64_t modification, uint32_t fetch_constant,
                                   bool& pending) {
  pending = false;
  rg::Shader::Translation* translation = shader.GetOrCreateTranslation(modification);
  auto host = host_shaders_.find(translation);
  if (host == host_shaders_.end() || host->second->state.load(std::memory_order_acquire) != kReady) return nullptr;
  auto it = tint_shaders_.find(translation);
  if (it == tint_shaders_.end()) {
    it = tint_shaders_.emplace(translation, std::make_unique<HostShader>()).first;
    {
      std::lock_guard<std::mutex> lock(jobs_mutex_);
      Job job{translation, it->second.get(), false};
      job.tint = true;
      job.tint_fetch = fetch_constant;
      jobs_.push_back(job);
    }
    jobs_cv_.notify_one();
  }
  uint32_t state = it->second->state.load(std::memory_order_acquire);
  pending = state == kPending;
  return state == kReady ? it->second->shader.RawPtr() : nullptr;
}

void ShaderCache::Worker() {
  rg::SpirvShaderTranslator translator(features_, true, true, false);
  // The scale the shaders revert where they read pixel positions and resolved textures (the SDK's recomp change 30).
  translator.SetFractionalResolutionScale(scale_.x, scale_.y);
  translator.SetSoftShadowFetchConstant(soft_shadow_fetch_constant_);  // D197
#if defined(__APPLE__)
  // MoltenVK's MSL makes each NoContraction operation an un-inlined call, which Apple GPUs spill registers around
  // (the M1 Air at 720p: 19.5 FPS with, 90 without); positions stay invariant (SetNoContraction).
  translator.SetNoContraction(false);
#endif
  while (!shutdown_.load(std::memory_order_acquire)) {
    Job job;
    {
      std::unique_lock<std::mutex> lock(jobs_mutex_);
      // Woken by new jobs, and every 50 ms to see a shutdown (the destructor does not lock).
      jobs_cv_.wait_for(lock, std::chrono::milliseconds(50),
                        [this] { return !jobs_.empty() || shutdown_.load(std::memory_order_acquire); });
      if (jobs_.empty()) continue;
      job = jobs_.front();
      jobs_.pop_front();
    }
    auto start = std::chrono::steady_clock::now();
    if (job.tint) {
      MakeTintShader(job);
    } else if (job.snow) {
      MakeSnowShader(job);
    } else if (job.motion) {
      MakeMotionShader(job);
    } else {
      Translate(translator, job);
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::lock_guard<std::mutex> lock(times_mutex_);
    times_.translation.Add(ms);
  }
}

// On a worker thread: the translation's SPIR-V, then its DiligentCore shader (DiligentCore creates device
// objects from any thread).
void ShaderCache::Translate(rg::SpirvShaderTranslator& translator, const Job& job) {
  rg::Shader::Translation* translation = job.translation;
  const rg::Shader& shader = translation->GetShader();
  uint64_t modification = translation->GetModification();
  bool vertex = shader.GetType() == rg::xenos::ShaderType::kVertex;
  auto finish = [&](uint32_t state) { job.host->state.store(state, std::memory_order_release); };
  bool translated = false;
  translator.SetQuadPredication(!vertex && QuadPredication(shader.GetUcodeDataHash()));  // D264
  try {
    translated = translator.TranslateAnalyzedShader(*translation);
  } catch (const std::exception& e) {
    REXLOG_ERROR("[native_x_renderer] translation threw: {}", e.what());
  }
  if (!translated) {
    REXLOG_ERROR("[native_x_renderer] {} shader {:016X} (modification {:016X}): translation failed",
                 vertex ? "vertex" : "pixel", shader.GetUcodeDataHash(), modification);
    diag::NoteShaderFailure();
    return finish(kFailed);
  }
  if (!translation->IsValid()) return finish(kFailed);
  // D922 (a diagnostic): pixel shaders that fetch textures with the computed LOD in per-pixel predicated code outside
  // D264's quad predication (their derivatives undefined where a quad splits), once each.
  if (!vertex && translator.DivergentLodFetches() && !QuadPredication(shader.GetUcodeDataHash())) {
    static std::mutex seen_mutex;
    static std::set<uint64_t> seen;
    std::lock_guard<std::mutex> lock(seen_mutex);
    if (seen.insert(shader.GetUcodeDataHash()).second)
      REXLOG_INFO("[native_x_renderer] pixel shader {:016X}: {} texture fetches with the computed LOD in predicated "
                  "code (not quad predicated, D922)", shader.GetUcodeDataHash(), translator.DivergentLodFetches());
  }
  // The translator writes no OpSource, which DiligentCore requires (D18).
  const std::vector<uint8_t>& binary = translation->GetTranslatedBinary();
  std::vector<uint32_t> spirv =
      spirv::PrepareForDiligent(reinterpret_cast<const uint32_t*>(binary.data()), binary.size() / 4);
  // Rendering plan stage 2 (5 Dec 2026): NXR_DUMP_SPIRV=<folder> writes each translated shader as it goes to the
  // driver (<vs|ps>_<hash>_<modification>.spv), for the Khronos SPIR-V validator (tools/spirv_check.py): a shader
  // that only one driver forgives shows there on any PC.
  static const std::string dump_dir = [] {
    const char* v = std::getenv("NXR_DUMP_SPIRV");
    return std::string(v ? v : "");
  }();
  if (!dump_dir.empty()) {
    std::error_code ec;
    std::filesystem::create_directories(dump_dir, ec);
    const std::string file = fmt::format("{}/{}_{:016X}_{:016X}.spv", dump_dir, vertex ? "vs" : "ps",
                                         shader.GetUcodeDataHash(), modification);
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(spirv.data()), std::streamsize(spirv.size() * 4));
  }

  std::string name = std::string(vertex ? "VS " : "PS ") + std::to_string(shader.GetUcodeDataHash()) + " mod " +
                     std::to_string(modification);
  ShaderCreateInfo create_info;
  create_info.Desc.Name = name.c_str();
  create_info.Desc.ShaderType = vertex ? SHADER_TYPE_VERTEX : SHADER_TYPE_PIXEL;
  create_info.Desc.UseCombinedTextureSamplers = false;
  create_info.EntryPoint = "main";
  create_info.ByteCode = spirv.data();
  create_info.ByteCodeSize = spirv.size() * 4;
  device_->CreateShader(create_info, &job.host->shader);
  if (!job.host->shader) {
    REXLOG_ERROR("[native_x_renderer] {}: DiligentCore did not accept the SPIR-V ({} bytes)", name, spirv.size() * 4);
    return finish(kFailed);
  }
  finish(kReady);
}

// On a worker thread: the motion vertex shader from a finished translation's SPIR-V (D48).
void ShaderCache::MakeMotionShader(const Job& job) {
  const rg::Shader::Translation* translation = job.translation;
  auto finish = [&](uint32_t state) { job.host->state.store(state, std::memory_order_release); };
  const std::vector<uint8_t>& binary = translation->GetTranslatedBinary();
  std::vector<uint32_t> motion =
      spirv::MakeMotionVertexShader(reinterpret_cast<const uint32_t*>(binary.data()), binary.size() / 4,
                                    kMotionPreviousLocation, kMotionCurrentLocation);
  if (motion.empty()) {
    // Not an error: the shader has no float constants, for one. Its draws get the camera's motion.
    REXLOG_DEBUG("[native_x_renderer] VS {:016X} (modification {:016X}): no motion vertex shader",
                 translation->GetShader().GetUcodeDataHash(), translation->GetModification());
    return finish(kFailed);
  }
  std::vector<uint32_t> spirv = spirv::PrepareForDiligent(motion.data(), motion.size());
  std::string name = "Motion VS " + std::to_string(translation->GetShader().GetUcodeDataHash()) + " mod " +
                     std::to_string(translation->GetModification());
  ShaderCreateInfo create_info;
  create_info.Desc.Name = name.c_str();
  create_info.Desc.ShaderType = SHADER_TYPE_VERTEX;
  create_info.Desc.UseCombinedTextureSamplers = false;
  create_info.EntryPoint = "main";
  create_info.ByteCode = spirv.data();
  create_info.ByteCodeSize = spirv.size() * 4;
  device_->CreateShader(create_info, &job.host->shader);
  if (!job.host->shader) {
    REXLOG_ERROR("[native_x_renderer] {}: DiligentCore did not accept the SPIR-V ({} bytes)", name, spirv.size() * 4);
    return finish(kFailed);
  }
  finish(kReady);
}

void ShaderCache::MakeSnowShader(const Job& job) {
  const rg::Shader::Translation* translation = job.translation;
  auto finish = [&](uint32_t state) { job.host->state.store(state, std::memory_order_release); };
  const std::vector<uint8_t>& binary = translation->GetTranslatedBinary();
  // The particles' brightness as their luminance; a flame's light covers at 0.6 of it, at most 0.9 (a snow puff); the
  // shade from 0.45 to white by the brightness over the cover to the power 0.3 (even a black smoke is snow, shaded).
  static constexpr float kLuminance[3] = {0.30f, 0.59f, 0.11f};
  std::vector<uint32_t> snow = spirv::MakeSnowPixelShader(reinterpret_cast<const uint32_t*>(binary.data()),
                                                          binary.size() / 4, kLuminance, 0.6f, 0.9f, 0.3f, 0.45f);
  if (snow.empty()) {
    REXLOG_INFO("[native_x_renderer] Christmas (D419): PS {:016X} cannot be made snow", translation->GetShader().GetUcodeDataHash());
    return finish(kFailed);
  }
  std::vector<uint32_t> spirv = spirv::PrepareForDiligent(snow.data(), snow.size());
  std::string name = "Snow PS " + std::to_string(translation->GetShader().GetUcodeDataHash());
  ShaderCreateInfo create_info;
  create_info.Desc.Name = name.c_str();
  create_info.Desc.ShaderType = SHADER_TYPE_PIXEL;
  create_info.Desc.UseCombinedTextureSamplers = false;
  create_info.EntryPoint = "main";
  create_info.ByteCode = spirv.data();
  create_info.ByteCodeSize = spirv.size() * 4;
  device_->CreateShader(create_info, &job.host->shader);
  if (!job.host->shader) {
    REXLOG_ERROR("[native_x_renderer] {}: DiligentCore did not accept the SPIR-V ({} bytes)", name, spirv.size() * 4);
    return finish(kFailed);
  }
  finish(kReady);
}

// On a worker thread: D533's tint pixel shader from a finished translation's SPIR-V.
void ShaderCache::MakeTintShader(const Job& job) {
  const rg::Shader::Translation* translation = job.translation;
  auto finish = [&](uint32_t state) { job.host->state.store(state, std::memory_order_release); };
  const std::vector<uint8_t>& binary = translation->GetTranslatedBinary();
  std::vector<uint32_t> tint = spirv::MakeTintPixelShader(reinterpret_cast<const uint32_t*>(binary.data()),
                                                          binary.size() / 4, job.tint_fetch);
  if (tint.empty()) {
    REXLOG_INFO("[native_x_renderer] grass tint (D533): PS {:016X} has no sample of fetch constant {} to swap",
                translation->GetShader().GetUcodeDataHash(), job.tint_fetch);
    return finish(kFailed);
  }
  std::vector<uint32_t> spirv = spirv::PrepareForDiligent(tint.data(), tint.size());
  std::string name = "Tint PS " + std::to_string(translation->GetShader().GetUcodeDataHash());
  ShaderCreateInfo create_info;
  create_info.Desc.Name = name.c_str();
  create_info.Desc.ShaderType = SHADER_TYPE_PIXEL;
  create_info.Desc.UseCombinedTextureSamplers = false;
  create_info.EntryPoint = "main";
  create_info.ByteCode = spirv.data();
  create_info.ByteCodeSize = spirv.size() * 4;
  device_->CreateShader(create_info, &job.host->shader);
  if (!job.host->shader) {
    REXLOG_ERROR("[native_x_renderer] {}: DiligentCore did not accept the SPIR-V ({} bytes)", name, spirv.size() * 4);
    return finish(kFailed);
  }
  REXLOG_INFO("[native_x_renderer] grass tint (D533): PS {:016X}'s samples of fetch constant {} swapped",
              translation->GetShader().GetUcodeDataHash(), job.tint_fetch);
  finish(kReady);
}

}  // namespace native_x_renderer
