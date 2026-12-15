// NativeXRenderer - the renderer (internal). See renderer.cpp.

#pragma once

#include <filesystem>
#include <native_x_renderer/native_x_renderer.h>

struct PPCContext;

namespace rex::system {
class IGraphicsSystem;
}  // namespace rex::system
namespace rex::ui {
class Window;
}  // namespace rex::ui
namespace native_x_renderer {
class StateTracker;
struct TrackedCall;
}  // namespace native_x_renderer

namespace native_x_renderer::renderer {

// Reads the native_x_renderer cvar. On: creates the host device on the game's window and sets the bfnative
// driver's hooks (`graphics`, or rex::system::bfnative_graphics() when null). Returns true if the renderer is on,
// so the hooks must report the calls.
bool Initialize(const Profile& profile, rex::system::IGraphicsSystem* graphics, rex::ui::Window* window,
                const std::filesystem::path& cache_root);

// See native_x_renderer::AspectFactor and native_x_renderer::SetGameAspectBox.
double AspectFactor();
// D150: the fixed GPU workload, timed once (run at a present after the start; its result a few frames later).
void GpuBenchmarkStart();
bool GpuBenchmarkResult(double* ms);
// D158: whether NVIDIA Image Scaling runs on this GPU, and the GPU's name; false until known.
bool NisSupport(bool* runs, std::string* gpu);
bool TemporalSupport(bool* fsr4, bool* fsr3, bool* xess, bool* dlss);
// D163: see native_x_renderer::NightLamps.
void NightLamps(const NightLamp* lamps, uint32_t count);
void SetWorldState(const WorldState& state);
WorldState CurrentWorldState();
void SnapWorld(double seconds);  // D221
void ClearGroundWeather(const char* why);  // D640
void NightModels(const NightModelLamps* models, uint32_t count);
void NightRooms(const NightRoom* rooms, uint32_t count);  // D222
void NightVehicleSeated(bool seated);
void SetMapArea(float x, float z, float reach);            // D208, D213
void SetStormPattern(const StormPattern& pattern);         // D228
void SetPlayerGroups(const float* xz, uint32_t count);     // D208
void SetFogMovers(const FogMover* movers, uint32_t count);  // D231
void FogBlast(const float position[3], float radius, float strength);
void FogShot(const float from[3], const float to[3], float strength);
// The stored pipelines made at start (D134).
void StorageProgress(uint32_t* queued, uint32_t* done, uint32_t* loading, uint32_t* finished);
void SetGameAspectBox(bool on);
// See native_x_renderer::BeginView and native_x_renderer::EndViewGeometry.
void BeginView(const float* scene_view_projection);
void EndViewGeometry();

// From the hook dispatch (native_x_renderer.cpp), on the render thread: each captures a command for the
// renderer (D71). OnEnter: before the original runs;
// OnLeave: an outermost device call finished, and the tracker holds the state after it.
void OnEnter(Call call, PPCContext& ctx, uint8_t* base, bool nested);
void OnLeave(const TrackedCall& tracked, StateTracker& tracker, PPCContext& ctx, uint8_t* base);
void OnFrameEnd(uint32_t frame);
bool DispatchReplay(Call call, StateTracker& tracker, const uint8_t* base);

}  // namespace native_x_renderer::renderer
