// NativeXRenderer - see include/native_x_renderer/native_x_renderer.h.
//
// This file owns the hook dispatch: the game's hooks (hooks.h) call detail::Enter/Leave around the
// original function while a feature is on, and the features (trace.cpp, observer.cpp) see every call
// with whether it is nested in another hooked call, and the end of every frame.

#include <native_x_renderer/hooks.h>
#include <native_x_renderer/native_x_renderer.h>
#include <array>
#include <algorithm>
#include <vector>
#include <mutex>
#include <cmath>
#include <chrono>

#include <rex/logging.h>

#include <atomic>
#include <memory>
#include <string_view>

#include "internal.h"
#include "observer.h"
#include "renderer.h"
#include "state.h"
#include "targets.h"
#include "trace.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace native_x_renderer {
namespace internal {

namespace {
constexpr CallInfo kCalls[] = {
#define NATIVE_X_RENDERER_CALL(id, arguments, flags) \
  {#id, arguments, flags, std::string_view(arguments).starts_with("dev")},
#include <native_x_renderer/calls.inc>
#undef NATIVE_X_RENDERER_CALL
};
static_assert(std::size(kCalls) == kCallCount);
}  // namespace

const CallInfo& Info(Call call) { return kCalls[size_t(call)]; }

uint32_t CurrentThreadId() {
#ifdef _WIN32
  return GetCurrentThreadId();
#else
  return 0;
#endif
}

}  // namespace internal

namespace {

bool g_trace = false;
bool g_observer = false;
bool g_renderer = false;
// The guest GPU state, for the observer and the renderer (state.h).
std::unique_ptr<StateTracker> g_tracker;
std::atomic<uint32_t> g_frame{0};
std::atomic<uint32_t> g_render_thread{0};  // the thread that presents
thread_local int t_depth = 0;
// Whether this thread's outermost call, and so the calls nested in it, goes to the state tracker and the
// renderer: a device call, or a call that writes into the device's command buffer (kPackets). The others
// (Lock, Unlock, the cache flush) are only traced: games make them from other threads too, while the
// render thread is inside a device call, and the tracker's call stack is not shared between threads (D61).
thread_local bool t_tracked = false;
// DeviceLayout::recording_flags and recording_mask: a command buffer device's calls are only traced.
uint32_t g_recording_flags = kUnknown;
uint8_t g_recording_mask = 0;

// The command buffer write pointer of the device of this thread's outermost recording call, at its entry (the observer
// learns which memory the recorded command buffers are in).
thread_local uint32_t t_recording_device = 0, t_recording_start = 0;
uint32_t g_command_buffer_write = kUnknown;
const Profile* g_profile = nullptr;

uint32_t Load32(const uint8_t* base, uint32_t address) { return internal::Load32(base, address); }

bool Recording(const internal::CallInfo& info, const PPCContext& ctx, const uint8_t* base) {
  if (!info.device || g_recording_flags == kUnknown || !g_recording_mask) return false;
  const uint32_t device = ctx.r3.u32;
  return device && (base[device + g_recording_flags] & g_recording_mask);
}

}  // namespace

const char* Describe() {
  return "NativeXRenderer 0.6 (--native_x_renderer draws with NativeXRenderer, the Xenos path otherwise; trace and observer)";
}

const char* CallName(Call call) {
  return size_t(call) < kCallCount ? internal::Info(call).name : "?";
}

void Initialize(const Profile& profile, rex::system::IGraphicsSystem* graphics, rex::ui::Window* window,
                const std::filesystem::path& cache_root) {
  REXLOG_INFO("[native_x_renderer] profile: {} (XDK {})", profile.game, profile.xdk_version);
  g_recording_flags = profile.device.recording_flags;
  g_recording_mask = profile.device.recording_mask;
  g_command_buffer_write = profile.device.command_buffer_write;
  g_profile = &profile;
  g_trace = trace::Initialize(profile);
  g_observer = observer::Initialize(profile, graphics);
  g_renderer = renderer::Initialize(profile, graphics, window, cache_root);
  if (g_observer || g_renderer) g_tracker = std::make_unique<StateTracker>(profile);
  // The observer's verification wants every call; the renderer only those that changed what the tracker models.
  // The observer reads the tracker's register file; the renderer applies the tracker's records on its own thread.
  if (g_tracker) {
    g_tracker->set_skip_empty_calls(!g_observer);
    g_tracker->set_apply_locally(g_observer);
    g_tracker->set_keep_record(g_renderer);
  }
  detail::g_hooks_active = g_trace || g_observer || g_renderer;
}

bool Renders() { return g_renderer; }

void StorageProgress(uint32_t* queued, uint32_t* done, uint32_t* loading, uint32_t* finished) {
  if (!g_renderer) {
    if (queued) *queued = 0;
    if (done) *done = 0;
    if (loading) *loading = 0;
    if (finished) *finished = 1;
    return;
  }
  renderer::StorageProgress(queued, done, loading, finished);
}

double AspectFactor() { return g_renderer ? renderer::AspectFactor() : 1.0; }

void GpuBenchmarkStart() {
  if (g_renderer) renderer::GpuBenchmarkStart();
}
bool GpuBenchmarkResult(double* ms) { return g_renderer && renderer::GpuBenchmarkResult(ms); }
bool NisSupport(bool* runs, std::string* gpu) { return g_renderer && renderer::NisSupport(runs, gpu); }
bool TemporalSupport(bool* fsr4, bool* fsr3, bool* xess, bool* dlss) {
  return g_renderer && renderer::TemporalSupport(fsr4, fsr3, xess, dlss);
}

// D163: kept whether the renderer runs yet or not (the level is read on a worker).
void NightLamps(const NightLamp* lamps, uint32_t count) { renderer::NightLamps(lamps, count); }
void SetWorldState(const WorldState& state) { renderer::SetWorldState(state); }
WorldState CurrentWorldState() { return renderer::CurrentWorldState(); }
void SnapWorld(double seconds) { renderer::SnapWorld(seconds); }
void ClearGroundWeather(const char* why) { renderer::ClearGroundWeather(why); }
void SetSkyDisco(const Disco& disco);  // sky.cpp
void SetDisco(const Disco& disco) { SetSkyDisco(disco); }  // Community Night 1 (sky.cpp)
void NightModels(const NightModelLamps* models, uint32_t count) { renderer::NightModels(models, count); }
void NightRooms(const NightRoom* rooms, uint32_t count) { renderer::NightRooms(rooms, count); }
void NightVehicleSeated(bool seated) { renderer::NightVehicleSeated(seated); }
void SetMapArea(float x, float z, float reach) { renderer::SetMapArea(x, z, reach); }
void SetStormPattern(const StormPattern& pattern) { renderer::SetStormPattern(pattern); }  // D228
void SetPlayerGroups(const float* xz, uint32_t count) { renderer::SetPlayerGroups(xz, count); }
void SetFogMovers(const FogMover* movers, uint32_t count) { renderer::SetFogMovers(movers, count); }  // D231
void FogBlast(const float position[3], float radius, float strength) { renderer::FogBlast(position, radius, strength); }
void FogShot(const float from[3], const float to[3], float strength) { renderer::FogShot(from, to, strength); }

void SetGameAspectBox(bool on) {
  if (g_renderer) renderer::SetGameAspectBox(on);
}

namespace {
struct HudMarker {
  float x, y;
  std::chrono::steady_clock::time_point at;
};
constexpr int kMarkerCell = 64, kMarkerColumns = (1280 + kMarkerCell - 1) / kMarkerCell,
              kMarkerRows = (720 + kMarkerCell - 1) / kMarkerCell;
std::mutex g_hud_markers_mutex;
std::array<std::vector<HudMarker>, kMarkerColumns * kMarkerRows> g_hud_markers;
int MarkerColumn(double x) { return std::clamp(int(std::floor(x / kMarkerCell)), 0, kMarkerColumns - 1); }
int MarkerRow(double y) { return std::clamp(int(std::floor(y / kMarkerCell)), 0, kMarkerRows - 1); }
}  // namespace

void NoteHudMarker(float x, float y) {
  if (!std::isfinite(x) || !std::isfinite(y)) return;
  const auto now = std::chrono::steady_clock::now();
  std::lock_guard lock(g_hud_markers_mutex);
  std::vector<HudMarker>& cell = g_hud_markers[MarkerRow(y) * kMarkerColumns + MarkerColumn(x)];
  std::erase_if(cell, [&](const HudMarker& m) {
    return now - m.at > std::chrono::milliseconds(200) || (m.x == x && m.y == y);
  });
  if (cell.size() < 1024) cell.push_back({x, y, now});
}

namespace {
struct ScopeNote {
  bool on = false;
  float right[3] = {}, up[3] = {}, back[3] = {}, tan_half_v = 0.5f, zoom = 1.0f;
  std::chrono::steady_clock::time_point at{};
};
std::mutex g_scope_mutex;
ScopeNote g_scope_note;
}  // namespace

void NoteScopeView(bool on, const float right[3], const float up[3], const float back[3], float tan_half_v_own, float zoom) {
  std::lock_guard lock(g_scope_mutex);
  ScopeNote& n = g_scope_note;
  n.on = on, n.zoom = std::isfinite(zoom) ? std::clamp(zoom, 0.0f, 2.0f) : 1.0f, n.at = std::chrono::steady_clock::now();
  for (int i = 0; i < 3; ++i) n.right[i] = right[i], n.up[i] = up[i], n.back[i] = back[i];
  n.tan_half_v = std::isfinite(tan_half_v_own) ? std::clamp(tan_half_v_own, 0.05f, 4.0f) : 0.5f;
}

bool ScopeView(float right[3], float up[3], float back[3], float& tan_half_v_own, float& zoom) {
  std::lock_guard lock(g_scope_mutex);
  const ScopeNote& n = g_scope_note;
  if (!n.on || std::chrono::steady_clock::now() - n.at > std::chrono::milliseconds(250)) return false;
  for (int i = 0; i < 3; ++i) right[i] = n.right[i], up[i] = n.up[i], back[i] = n.back[i];
  tan_half_v_own = n.tan_half_v, zoom = n.zoom;
  return true;
}

namespace {
struct ListenerNote {
  float eye[3] = {}, right[3] = {}, forward[3] = {};
  std::chrono::steady_clock::time_point at{};
  bool known = false;
};
std::mutex g_listener_mutex;
ListenerNote g_listener_note;
}  // namespace

void NoteListenerView(const float eye[3], const float right[3], const float forward[3]) {
  float r[3], f[3];
  const float lr = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
  const float lf = std::sqrt(forward[0] * forward[0] + forward[1] * forward[1] + forward[2] * forward[2]);
  if (!(lr > 1e-6f) || !(lf > 1e-6f) || !std::isfinite(eye[0] + eye[1] + eye[2])) return;
  for (int i = 0; i < 3; ++i) r[i] = right[i] / lr, f[i] = forward[i] / lf;
  std::lock_guard lock(g_listener_mutex);
  ListenerNote& n = g_listener_note;
  for (int i = 0; i < 3; ++i) n.eye[i] = eye[i], n.right[i] = r[i], n.forward[i] = f[i];
  n.at = std::chrono::steady_clock::now(), n.known = true;
}

bool ListenerView(float eye[3], float right[3], float forward[3], double* age) {
  std::lock_guard lock(g_listener_mutex);
  const ListenerNote& n = g_listener_note;
  if (!n.known) return false;
  for (int i = 0; i < 3; ++i) eye[i] = n.eye[i], right[i] = n.right[i], forward[i] = n.forward[i];
  if (age) *age = std::chrono::duration<double>(std::chrono::steady_clock::now() - n.at).count();
  return true;
}

namespace {
std::atomic<int64_t> g_eye_covered_at{0};
std::atomic<bool> g_eye_covered{false};
}  // namespace
void NoteEyeCovered(bool covered) {
  g_eye_covered.store(covered, std::memory_order_relaxed);
  g_eye_covered_at.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
}
bool EyeCovered(double* age) {
  const int64_t at = g_eye_covered_at.load(std::memory_order_relaxed);
  if (age)
    *age = at ? std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch() -
                                              std::chrono::steady_clock::duration(at)).count()
              : 1e9;
  return at && g_eye_covered.load(std::memory_order_relaxed);
}
namespace {  // D298
std::atomic<int64_t> g_rain_here_at{0};
std::atomic<float> g_rain_here{0.0f}, g_wet_here{0.0f};
}  // namespace
void NoteRainHere(float rain, float wet) {
  g_rain_here.store(std::isfinite(rain) ? std::clamp(rain, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
  g_wet_here.store(std::isfinite(wet) ? std::clamp(wet, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
  g_rain_here_at.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
}
float RainHere(double* age, float* wet) {
  const int64_t at = g_rain_here_at.load(std::memory_order_relaxed);
  if (age)
    *age = at ? std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch() -
                                              std::chrono::steady_clock::duration(at)).count()
              : 1e9;
  if (wet) *wet = at ? g_wet_here.load(std::memory_order_relaxed) : 0.0f;
  return at ? g_rain_here.load(std::memory_order_relaxed) : 0.0f;
}
namespace {  // D299
std::atomic<int64_t> g_wind_here_at{0};
std::atomic<float> g_wind_here{1.0f}, g_wind_stirred{0.0f};
}  // namespace
void NoteWindHere(float share, float stirred) {
  g_wind_here.store(std::isfinite(share) ? std::clamp(share, 0.0f, 4.0f) : 1.0f, std::memory_order_relaxed);
  g_wind_stirred.store(std::isfinite(stirred) ? std::clamp(stirred, 0.0f, 1.0f) : 0.0f, std::memory_order_relaxed);
  g_wind_here_at.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
}
float WindHere(double* age, float* stirred) {
  const int64_t at = g_wind_here_at.load(std::memory_order_relaxed);
  if (age)
    *age = at ? std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch() -
                                              std::chrono::steady_clock::duration(at)).count()
              : 1e9;
  if (stirred) *stirred = at ? g_wind_stirred.load(std::memory_order_relaxed) : 0.0f;
  return at ? g_wind_here.load(std::memory_order_relaxed) : 1.0f;
}

std::atomic<int64_t> g_game_menu_at{0};
void NoteGameMenu() {
  g_game_menu_at.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
}
bool GameMenuRecently() {
  const int64_t at = g_game_menu_at.load(std::memory_order_relaxed);
  return at && std::chrono::steady_clock::now().time_since_epoch().count() - at <
                   std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::milliseconds(1500)).count();
}

bool NearHudMarker(double x, double y, double radius, double* marker_x, double* marker_y, bool newest) {
  std::lock_guard lock(g_hud_markers_mutex);
  const auto now = std::chrono::steady_clock::now();
  double best = radius * radius;
  bool found = false;
  std::chrono::steady_clock::time_point latest{};
  for (int row = MarkerRow(y - radius); row <= MarkerRow(y + radius); ++row) {
    for (int column = MarkerColumn(x - radius); column <= MarkerColumn(x + radius); ++column) {
      for (const HudMarker& m : g_hud_markers[row * kMarkerColumns + column]) {
        if (now - m.at > std::chrono::milliseconds(200)) continue;
        const double dx = m.x - x, dy = m.y - y;
        if (newest) {
          if (dx * dx + dy * dy > radius * radius || (found && m.at <= latest)) continue;
          latest = m.at, found = true;
        } else {
          if (dx * dx + dy * dy > best) continue;
          best = dx * dx + dy * dy, found = true;
        }
        if (marker_x) *marker_x = m.x;
        if (marker_y) *marker_y = m.y;
      }
    }
  }
  return found;
}

void BeginView(const float* scene_view_projection) {
  if (g_renderer) renderer::BeginView(scene_view_projection);
}

void EndViewGeometry() {
  if (g_renderer) renderer::EndViewGeometry();
}

void RecordAttachedCameraMove(const float* position, const float* move, const float* placed);  // draw.cpp
void RecordAdsBlend(float blend);  // dof.cpp
void SetAdsBlend(float blend) { RecordAdsBlend(blend); }
namespace {
std::atomic<int64_t> g_object_blur_paused_until{0};  // steady clock ticks
}  // namespace
void SetObjectMotionBlurPaused() {
  g_object_blur_paused_until.store(
      (std::chrono::steady_clock::now() + std::chrono::milliseconds(250)).time_since_epoch().count(),
      std::memory_order_relaxed);
}
bool ObjectMotionBlurPaused() {
  return g_object_blur_paused_until.load(std::memory_order_relaxed) >=
         std::chrono::steady_clock::now().time_since_epoch().count();
}
void RecordHideCrosshair();  // draw.cpp
void HideCrosshair() { RecordHideCrosshair(); }
void RecordWeaponLayerMove(const float* move, float fov_degrees);  // draw.cpp
void SetWeaponLayerMove(const float* move, float fov_degrees) { RecordWeaponLayerMove(move, fov_degrees); }
void RecordHeldFlagMatrices(const float* pole, const float* flag);  // draw.cpp (D551)
void SetHeldFlagMatrices(const float* pole, const float* flag) { RecordHeldFlagMatrices(pole, flag); }
void SetAttachedCameraMove(const float* position, const float* move, const float* placed) {
  RecordAttachedCameraMove(position, move, placed);
}
// D605: the local soldier's camera's eye (SetMainCameraEye) and when it came, for MainCameraEyeNow (renderer.cpp).
namespace {
std::atomic<float> g_main_eye[3];
std::atomic<int64_t> g_main_eye_at{0};  // steady clock ticks
}  // namespace
void SetMainCameraEye(const float* eye) {
  if (!eye || !std::isfinite(eye[0]) || !std::isfinite(eye[1]) || !std::isfinite(eye[2])) return;
  for (int i = 0; i < 3; ++i) g_main_eye[i].store(eye[i], std::memory_order_relaxed);
  g_main_eye_at.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_release);
}
bool MainCameraEyeNow(double eye[3]) {
  const int64_t at = g_main_eye_at.load(std::memory_order_acquire);
  if (!at || std::chrono::steady_clock::now().time_since_epoch().count() - at >
                 std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::milliseconds(250)).count())
    return false;
  for (int i = 0; i < 3; ++i) eye[i] = g_main_eye[i].load(std::memory_order_relaxed);
  return true;
}

namespace detail {

bool g_hooks_active = false;

void Enter(Call call, PPCContext& ctx, uint8_t* base) {
  if (t_depth == 0 && g_tracker) {
    // A game that commits its inline draws itself (an inlined EndVertices, D77): the draw its last BeginVertices
    // tracked is handed on as an EndVertices before the next device call, if the game committed it.
    const internal::CallInfo& info = internal::Info(call);
    if (info.device || (info.flags & internal::kPackets)) {
      if (const TrackedCall* tracked = g_tracker->TakeCommittedInlineDraw(base)) {
        uint64_t r3 = ctx.r3.u64;
        ctx.r3.u64 = tracked->device;
        if (g_trace) {
          trace::OnEnter(Call::kEndVertices, ctx, base, false, false);
          trace::OnLeave(Call::kEndVertices, ctx, base);
        }
        if (g_observer) observer::OnLeave(*tracked, *g_tracker);
        if (g_renderer) {
          renderer::OnEnter(Call::kEndVertices, ctx, base, false);
          renderer::OnLeave(*tracked, *g_tracker, ctx, base);
        }
        ctx.r3.u64 = r3;
      }
    }
  }
  bool nested = t_depth++ > 0;
  if (!nested) {
    const internal::CallInfo& info = internal::Info(call);
    const bool recording = Recording(info, ctx, base);
    t_tracked = (info.device || (info.flags & internal::kPackets)) && !recording;
    t_recording_device = recording && g_command_buffer_write != kUnknown ? ctx.r3.u32 : 0;
    if (t_recording_device) t_recording_start = Load32(base, t_recording_device + g_command_buffer_write);
  }
  if (g_trace) {
    uint32_t render = g_render_thread.load(std::memory_order_relaxed);
    trace::OnEnter(call, ctx, base, nested, render && render != internal::CurrentThreadId());
  }
  if (!t_tracked) return;
  if (g_tracker) g_tracker->Enter(call, ctx.r3.u32, base, nested);
  if (g_renderer) renderer::OnEnter(call, ctx, base, nested);
}

void Leave(Call call, PPCContext& ctx, uint8_t* base) {
  bool nested = --t_depth > 0;
  if (g_trace) trace::OnLeave(call, ctx, base);
  if (!nested && t_recording_device) {
    // The write pointer holds the last dword written: the call's packets are (start, end].
    const uint32_t start = t_recording_start + 4, end = Load32(base, t_recording_device + g_command_buffer_write) + 4;
    if (g_observer) observer::OnRecorded(start, end);
    if ((internal::Info(call).flags & internal::kDraw) && end > start && end - start < 0x10000 && g_profile) {
      // The surfaces this draw renders into, for its replay at RunCommandBuffer.
      const DeviceLayout& d = g_profile->device;
      std::array<SurfaceSnapshot, 5> surfaces{};
      for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t object =
            Load32(base, t_recording_device + (i < 4 ? d.render_targets + 4 * i : d.depth_stencil));
        const GuestSurface s = ReadSurface(base, object, i == 4, g_profile->objects);
        surfaces[i] = {s.object, s.surface_info, s.info, s.width, s.height};
      }
      NoteRecordedDraw(internal::GpuAddress(start), internal::GpuAddress(end - 4) + 4, surfaces);
    }
    t_recording_device = 0;
  }
  if (g_tracker && t_tracked && (internal::Info(call).flags & internal::kReplay) && !nested) {
    // A recorded command buffer run: each recorded draw goes on as a draw of its own, in order, then the call.
    const TrackedCall* tracked =
        g_renderer && !g_observer && renderer::DispatchReplay(call, *g_tracker, base)
            ? nullptr
            : g_tracker->LeaveReplay(call, base, nested, [&](const TrackedCall& draw) {
                if (g_observer) observer::OnLeave(draw, *g_tracker);
                if (g_renderer) renderer::OnLeave(draw, *g_tracker, ctx, base);
              });
    if (tracked) {
      if (g_observer) observer::OnLeave(*tracked, *g_tracker);
      if (g_renderer) renderer::OnLeave(*tracked, *g_tracker, ctx, base);
    }
  } else if (g_tracker && t_tracked) {
    if (const TrackedCall* tracked = g_tracker->Leave(call, base, nested)) {
      if (g_observer) observer::OnLeave(*tracked, *g_tracker);
      if (g_renderer) renderer::OnLeave(*tracked, *g_tracker, ctx, base);
    }
  }
  if ((internal::Info(call).flags & internal::kFrameEnd) && !nested) {
    g_render_thread.store(internal::CurrentThreadId(), std::memory_order_relaxed);
    uint32_t frame = g_frame.fetch_add(1, std::memory_order_relaxed) + 1;
    if (g_trace) trace::OnFrameEnd(frame);
    if (g_observer) observer::OnFrameEnd(frame);
    if (g_renderer) renderer::OnFrameEnd(frame);
  }
}

}  // namespace detail

}  // namespace native_x_renderer
