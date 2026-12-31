"""The test of the game side API of Reborn 0.4.8.14 (task T-0244, track api). Four parts, each needs local/reborn-0814 of
the main checkout (Reborn 7d2d6147, read only; nothing of it is committed):

1. settings: ../settings.py --check, every NativeXRenderer setting of 0.4.8.14 with its default in ../settings.cpp.
2. names: names.py, no name, header or setting of NativeXRenderer that Reborn's src uses is missing.
3. rules: test_api.cpp against NativeXRenderer's own header (the layouts) and its own functions, taken from its src into
   the ignored build folder (nxr_api.cc) with stand ins for what they touch, on random calls, seeds 1 to 3. Both sides
   run on a clock the test holds, so an edge of a time window is hit exactly.
4. reborn: every file of Reborn's src compiled (syntax only) with the flags of its own developer build
   (local/reborn-0814/bf/out/build/bf-dev, read with ninja's compdb tool), once with NativeXRenderer's include folder and
   once with ours in its place. Both developer flags and release flags (no BF_DEV_TOOLS). Our settings.cpp and
   compat.cpp are compiled with the same flags, once on ReXGlue's rex/cvar.h and once on our layer's
   (port/reborn/include). A file that fails with NativeXRenderer's own folder is reported and not counted. On Windows
   alone: the flags are those of the original's build for Windows.

Usage: python -I port/renderer/features/api/test/run.py [--part settings|names|rules|reborn ...] [--rounds N]
       [--seed N ...] [--jobs N]
"""
import argparse
import concurrent.futures
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
API = HERE.parent
ROOT = HERE.parents[4]
sys.path.insert(0, str(ROOT / 'scripts'))
import bflib  # noqa: E402

NXR = 'bf/third_party/native-x-renderer'
BUILD = 'bf/out/build/bf-dev'
RULE = 'CXX_COMPILER__bf1943_unscanned_RelWithDebInfo'


def clang():
    # Ubuntu's has its number in its name, and WSL offers Windows' own, which cannot read a path of Linux.
    for name in ('clang++', 'clang++.exe') if os.name == 'nt' else ('clang++-20', 'clang++'):
        found = shutil.which(name)
        if found:
            return found
    sys.exit('run.py: clang++ not found')


def function_text(text, head, where):
    """One function, from its first line to the closing brace in column 0."""
    start = text.find(head)
    if start < 0:
        sys.exit('run.py: %s has no %s' % (where, head))
    end = text.find('\n}\n', start)
    if end < 0:
        sys.exit('run.py: %s: the end of %s is not found' % (where, head))
    return text[start:end + 3]


def span(text, first, last, where):
    """From the line `first` to the end of the line `last` after it."""
    start = text.find(first)
    end = text.find(last, start)
    if start < 0 or end < 0:
        sys.exit('run.py: %s: %s ... %s is not found' % (where, first[:40], last[:40]))
    return text[start:text.find('\n', end) + 1]


def upto(text, first, head, where):
    """From the line `first` to the end of the function whose first line is `head` after it."""
    start = text.find(first)
    at = text.find(head, start)
    if start < 0 or at < 0:
        sys.exit('run.py: %s: %s ... %s is not found' % (where, first[:40], head[:40]))
    end = text.find('\n}\n', at)
    return text[start:end + 3]


def space(name, *pieces):
    """The pieces of one file in a namespace of their own: many keep a g_mutex."""
    return ['namespace %s {' % name, *pieces, '}  // namespace ' + name]


def nxr_source(reborn):
    """NativeXRenderer's functions of the test with the test's clock and stand ins (never committed)."""
    src = reborn / NXR / 'src'

    def read(name):
        return (src / name).read_text(encoding='utf-8')

    top, draw, diag, renderer = read('native_x_renderer.cpp'), read('draw.cpp'), read('diag.cpp'), read('renderer.cpp')
    terrain, christmas, ice = read('terrain.cpp'), read('christmas.cpp'), read('christmas_ice.cpp')
    decal, rings, boss = read('ground_decal.cpp'), read('ground_rings.cpp'), read('xmas_boss.cpp')
    comfort, show = read('screen_comfort.cpp'), read('community_show.cpp')
    fog = (reborn / 'bf/third_party/weathersphere/backends/diligent/ground_fog.h').read_text(encoding='utf-8')
    pusher = span(fog, '  struct Pusher {', '  };', 'ground_fog.h')
    max_pushers = re.search(r'static constexpr int kMaxPushers = \d+;', fog)
    if not max_pushers:
        sys.exit('run.py: ground_fog.h has no kMaxPushers')
    # The answer's rule of TerrainProbe::Run, from the slot's lock to the end of its two cases.
    answer = span(terrain, '      if (v[0] == g_probe.id && v[0] >= kCameraProbeBase) {', '      sent_ = false;', 'terrain.cpp')
    answer = answer[:answer.rindex('      sent_ = false;')]
    parts = [
        '// Taken by run.py from NativeXRenderer in local/reborn-0814. Never committed.',
        '#include <native_x_renderer/native_x_renderer.h>',
        '#include <algorithm>', '#include <array>', '#include <atomic>', '#include <chrono>', '#include <cmath>',
        '#include <cstring>', '#include <mutex>', '#include <vector>',
        '#define REXLOG_INFO(...) ((void)0)',
        'namespace native_x_renderer {',
        'namespace { std::chrono::steady_clock::duration g_offset{}; }',
        # The held clock: an hour, plus what the test moved it by, as ours (hold_clock_for_test).
        'std::chrono::steady_clock::time_point bf_test_now() {',
        '  return std::chrono::steady_clock::time_point(std::chrono::hours(1)) + g_offset;', '}',
        'void ChristmasBlast(const float*, float) {}', 'void ChristmasWantHeads() {}', 'bool SkyLightningOn() { return true; }',
        span(top, 'namespace {\nstruct HudMarker {', '}  // namespace', 'native_x_renderer.cpp'),
        function_text(top, 'void NoteHudMarker(float x, float y) {', 'native_x_renderer.cpp'),
        function_text(top, 'bool NearHudMarker(double x, double y, double radius', 'native_x_renderer.cpp'),
        span(draw, 'namespace {\nstd::mutex g_sun_source_mutex;', '}  // namespace', 'draw.cpp'),
        function_text(draw, 'bool ShadowSourceDirection(const float game_ray[3], float out_ray[3]) {', 'draw.cpp'),
        'namespace diag {', 'namespace {',
        span(diag, 'constexpr int kMaxSections = ', 'uint64_t g_gpu_timed[kMaxSections]', 'diag.cpp'),
        '}  // namespace',
        function_text(diag, 'void NoteGpuSection(uint64_t frame, int id, const char* name, double ms) {', 'diag.cpp'),
        '}  // namespace diag',
        function_text(diag, 'const char* FrameSliceName(int slice) {', 'diag.cpp'),
        function_text(diag, 'uint32_t GpuSectionTotals(GpuSectionTotal* out, uint32_t max) {', 'diag.cpp'),
        function_text(diag, 'uint32_t GpuSectionsOfFrame(uint64_t frame, GpuSection* out, uint32_t max) {', 'diag.cpp'),
        'namespace renderer {',
        'class GroundFog {', ' public:', '  ' + max_pushers.group(0), pusher, '};',
        # The state these functions keep, declared as renderer.cpp declares it.
        'struct FogPush {', '  std::mutex mutex;', '  std::vector<GroundFog::Pusher> movers, once;',
        '  std::chrono::steady_clock::time_point movers_at{};', '};', 'FogPush g_fog_push;',
        'std::mutex g_storm_pattern_mutex;', 'std::vector<uint8_t> g_storm_pattern_bytes;',
        'StormPattern g_storm_pattern_meta;', 'bool g_storm_pattern_new = false;',
        'std::mutex g_night_lamps_mutex;', 'std::vector<NightRoom> g_night_rooms;', 'uint64_t g_night_rooms_version = 0;',
        'std::atomic<uint32_t> g_frames_captured{0}, g_frames_presented_shared{0}, g_frames_shown_shared{0};',
        span(renderer, 'class RecentMedian {', '  std::atomic<int64_t> stamp_{0};', 'renderer.cpp') + '};',
        'RecentMedian g_recent_gpu_ms, g_recent_renderer_ms;',
        function_text(renderer, 'void SetStormPattern(const StormPattern& pattern) {', 'renderer.cpp'),
        function_text(renderer, 'void SetFogMovers(const FogMover* movers, uint32_t count) {', 'renderer.cpp'),
        function_text(renderer, 'void FogBlast(const float position[3], float radius, float strength) {', 'renderer.cpp'),
        function_text(renderer, 'void FogShot(const float from[3], const float to[3], float strength) {', 'renderer.cpp'),
        function_text(renderer, 'void NightRooms(const NightRoom* rooms, uint32_t count) {', 'renderer.cpp'),
        '}  // namespace renderer',
        function_text(renderer, 'uint32_t FramesAheadOfRenderer(bool to_the_gpu) {', 'renderer.cpp'),
        function_text(renderer, 'bool RecentFrameCosts(float* gpu_ms, float* renderer_ms) {', 'renderer.cpp'),
        upto(top, 'namespace {  // D298', 'float WindHere(double* age, float* stirred) {', 'native_x_renderer.cpp'),
        upto(top, 'namespace {\nstd::atomic<float> g_main_eye[3];', 'bool MainCameraEyeNow(double eye[3]) {',
             'native_x_renderer.cpp'),
        *space('held', upto(draw, 'namespace {\nstd::mutex g_held_mutex;', 'void RecordHeldFlagMatrices(', 'draw.cpp')),
        *space('probe', 'namespace {', span(terrain, 'struct Probe {', '} g_probe;', 'terrain.cpp'),
               span(terrain, 'constexpr uint32_t kCameraProbeBase', '} g_camera_ground;', 'terrain.cpp'), '}  // namespace',
               function_text(terrain, 'void GroundProbe(float x, float z, uint32_t id) {', 'terrain.cpp'),
               function_text(terrain, 'bool GroundProbeResult(uint32_t* id, float* ground) {', 'terrain.cpp'),
               function_text(terrain, 'bool CameraGround(float x, float z, float* ground) {', 'terrain.cpp'),
               'void answer(uint32_t id, float ground) {', '  const uint32_t v[2] = {id, 0};',
               '  std::lock_guard lock(g_probe.mutex);', answer, '}'),
        *space('christmas', 'uint32_t g_clears = 0;',
               upto(christmas, 'namespace {\nstd::atomic<bool> g_on_now{false};', 'bool ChristmasOn() {', 'christmas.cpp'),
               'void ClearGroundWeather(const char*) { ++g_clears; }',
               upto(christmas, 'namespace {\nstd::mutex g_event_snow_mutex;', 'void SetEventSnow(float fall, float cover) {',
                    'christmas.cpp')),
        *space('ice', span(ice, 'struct Field {', '} g_field;', 'christmas_ice.cpp'),
               function_text(ice, 'void SetFrozenIce(const uint8_t* field', 'christmas_ice.cpp')),
        *space('decal', span(decal, 'struct Given {', '} g_given;', 'ground_decal.cpp'),
               function_text(decal, 'void SetGroundDecal(const GroundDecal* d) {', 'ground_decal.cpp')),
        *space('rings', upto(rings, 'std::mutex g_mutex;', 'int64_t NowMs() {', 'ground_rings.cpp'),
               function_text(rings, 'uint32_t Current(std::array<GroundRing, kMaxGroundRings>& out) {', 'ground_rings.cpp'),
               function_text(rings, 'void SetGroundRings(const GroundRing* rings, uint32_t count) {', 'ground_rings.cpp'),
               'bool GroundRingsDrawn() { return NowMs() - g_drawn_at.load(std::memory_order_relaxed) < 250; }'),
        *space('boss', upto(boss, 'namespace {\nusing Clock = std::chrono::steady_clock;',
                            'bool BossQuaking(float* strength, double* since, double* length) {', 'xmas_boss.cpp'),
               upto(boss, 'namespace {\nstd::atomic<int64_t> g_boss_round_at{0};', 'float BossStormNow() {', 'xmas_boss.cpp')),
        *space('comfort', span(comfort, 'std::mutex g_colour_mutex;', 'bool g_colour_on = false;', 'screen_comfort.cpp'),
               function_text(comfort, 'void SetColourFilter(const float matrix[9]) {', 'screen_comfort.cpp')),
        *space('show', upto(show, 'namespace {\nstd::mutex g_disco_mutex;', 'static Disco SkyDisco() {', 'community_show.cpp')),
    ]
    if rings.find('bool GroundRingsDrawn() { return NowMs() - g_drawn_at.load(std::memory_order_relaxed) < 250; }') < 0:
        sys.exit('run.py: ground_rings.cpp has another GroundRingsDrawn')
    # The API's own lines (native_x_renderer.cpp): each forwards to renderer::.
    for head in ('void NightRooms(const NightRoom* rooms, uint32_t count) {',
                 'void SetStormPattern(const StormPattern& pattern) {',
                 'void SetFogMovers(const FogMover* movers, uint32_t count) {',
                 'void FogBlast(const float position[3], float radius, float strength) {',
                 'void FogShot(const float from[3], const float to[3], float strength) {'):
        at = top.find(head)
        if at < 0:
            sys.exit('run.py: native_x_renderer.cpp has no %s' % head)
        parts.append(top[at:top.find('\n', at)])
    parts.append(TEST_SIDE)
    parts.append('}  // namespace native_x_renderer')
    text = '\n'.join(parts)
    return re.sub(r'(?:std::chrono::steady_clock|(?<![\w:])Clock)::now\(\)', 'bf_test_now()', text) + '\n'


# The test's hold on NativeXRenderer's state (test_api.cpp declares these).
TEST_SIDE = r'''
namespace test {
void advance(double seconds) {
  g_offset += std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
}
void set_sun_source(bool valid, double sun_azimuth, double sun_elevation, double steep, double light_azimuth,
                    double light_elevation) {
  std::lock_guard lock(g_sun_source_mutex);
  g_sun_source.valid = valid, g_sun_source.sun_azimuth = sun_azimuth, g_sun_source.sun_elevation = sun_elevation;
  g_sun_source.steep = steep, g_sun_source.light_azimuth = light_azimuth, g_sun_source.light_elevation = light_elevation;
}
void note_gpu_section(uint64_t frame, int id, const char* name, double ms) { diag::NoteGpuSection(frame, id, name, ms); }
struct Storm {
  std::vector<uint8_t> bytes;
  StormPattern meta;
  bool fresh = false;
};
Storm storm() {
  std::lock_guard lock(renderer::g_storm_pattern_mutex);
  return Storm{renderer::g_storm_pattern_bytes, renderer::g_storm_pattern_meta, renderer::g_storm_pattern_new};
}
struct Pusher {
  int kind;
  float position[3], velocity[3], radius, strength, axis[2], half[2];
};
std::vector<Pusher> copy(const std::vector<renderer::GroundFog::Pusher>& in) {
  std::vector<Pusher> out;
  for (const auto& p : in) {
    Pusher q{p.kind, {}, {}, p.radius, p.strength, {p.axis[0], p.axis[1]}, {p.half[0], p.half[1]}};
    std::memcpy(q.position, p.position, sizeof(q.position));
    std::memcpy(q.velocity, p.velocity, sizeof(q.velocity));
    out.push_back(q);
  }
  return out;
}
std::vector<Pusher> movers() {
  std::lock_guard lock(renderer::g_fog_push.mutex);
  return copy(renderer::g_fog_push.movers);
}
std::vector<Pusher> once() {
  std::lock_guard lock(renderer::g_fog_push.mutex);
  std::vector<Pusher> out = copy(renderer::g_fog_push.once);
  renderer::g_fog_push.once.clear();
  return out;
}
std::vector<NightRoom> rooms() {
  std::lock_guard lock(renderer::g_night_lamps_mutex);
  return renderer::g_night_rooms;
}
uint64_t rooms_version() {
  std::lock_guard lock(renderer::g_night_lamps_mutex);
  return renderer::g_night_rooms_version;
}
void note_gpu_frame(double ms) { renderer::g_recent_gpu_ms.Add(ms); }
void note_renderer_frame(double ms) { renderer::g_recent_renderer_ms.Add(ms); }
void count_frames(uint32_t captured, uint32_t presented, uint32_t shown) {
  renderer::g_frames_captured += captured, renderer::g_frames_presented_shared += presented;
  renderer::g_frames_shown_shared += shown;
}
bool probe_asked(float* x, float* z, uint32_t* id) {
  std::lock_guard lock(probe::g_probe.mutex);
  *x = probe::g_probe.x, *z = probe::g_probe.z, *id = probe::g_probe.id;
  return probe::g_probe.asked;
}
bool event_snow(float* fall, float* cover) { return christmas::EventSnow(fall, cover); }
uint32_t christmas_clears() { return christmas::g_clears; }
struct Ice {
  std::vector<uint8_t> bytes;
  uint32_t width, height;
  float x0, z0, cell, top;
  bool set;
};
Ice frozen_ice() {
  std::lock_guard lock(ice::g_field.mutex);
  const ice::Field& f = ice::g_field;
  return {f.bytes, f.width, f.height, f.x0, f.z0, f.cell, f.top, f.set.load()};
}
struct Decal {
  std::vector<float> vertices;
  std::vector<uint8_t> rgba;
  uint32_t width, height;
  float right[2], up[2], fade[2];
  bool set;
};
Decal ground_decal() {
  std::lock_guard lock(decal::g_given.mutex);
  const decal::Given& g = decal::g_given;
  return {g.vertices, g.rgba, g.width, g.height, {g.right[0], g.right[1]}, {g.up[0], g.up[1]}, {g.fade[0], g.fade[1]},
          g.set.load()};
}
std::vector<GroundRing> ground_rings() {
  std::array<GroundRing, kMaxGroundRings> out;
  const uint32_t n = rings::Current(out);
  return {out.begin(), out.begin() + n};
}
void note_rings_drawn() { rings::g_drawn_at.store(rings::NowMs()); }
bool boss_scene(BossScene* out) {  // as ChristmasBoss::Draw takes it (its first lines)
  std::lock_guard lock(boss::g_mutex);
  if (!boss::g_scene.on || bf_test_now() - boss::g_scene_at > std::chrono::seconds(1)) return false;
  *out = boss::g_scene;
  return true;
}
bool colour(float m[9]) {
  std::lock_guard lock(comfort::g_colour_mutex);
  std::memcpy(m, comfort::g_colour, sizeof(comfort::g_colour));
  return comfort::g_colour_on;
}
Disco disco() { return show::SkyDisco(); }
bool held(bool have[2], float matrix[2][16]) {  // as DrawPath::HeldFrame takes them
  have[0] = have[1] = false;
  if (!held::g_held_any.load()) return false;
  std::lock_guard lock(held::g_held_mutex);
  if (bf_test_now() > held::g_held_until) return false;
  for (int i = 0; i < 2; ++i) {
    have[i] = held::g_held_have[i];
    std::memcpy(matrix[i], held::g_held_matrix[i], sizeof(held::g_held_matrix[i]));
  }
  return have[0] || have[1];
}
void reset() {
  g_offset = {};
  {
    std::lock_guard lock(g_hud_markers_mutex);
    for (auto& cell : g_hud_markers) cell.clear();
  }
  set_sun_source(false, 0, 0, 0, 0, 0);
  g_sun_source_fed_until = 0;
  {
    std::lock_guard lock(diag::g_gpu_mutex);
    for (auto& f : diag::g_gpu_frames) f = diag::GpuFrame{};
    for (int i = 0; i < diag::kMaxSections; ++i)
      diag::g_gpu_names[i] = nullptr, diag::g_gpu_sum[i] = 0, diag::g_gpu_timed[i] = diag::g_gpu_last[i] = 0;
  }
  {
    std::lock_guard lock(renderer::g_storm_pattern_mutex);
    renderer::g_storm_pattern_bytes.clear();
    renderer::g_storm_pattern_meta = StormPattern{};
    renderer::g_storm_pattern_new = false;
  }
  {
    std::lock_guard lock(renderer::g_fog_push.mutex);
    renderer::g_fog_push.movers.clear();
    renderer::g_fog_push.once.clear();
  }
  {
    std::lock_guard lock(renderer::g_night_lamps_mutex);
    renderer::g_night_rooms.clear();
    renderer::g_night_rooms_version = 0;
  }
  // (The medians hold atomics, so they are made again in place.)
  for (renderer::RecentMedian* m : {&renderer::g_recent_gpu_ms, &renderer::g_recent_renderer_ms})
    m->~RecentMedian(), new (m) renderer::RecentMedian();
  renderer::g_frames_captured = 0, renderer::g_frames_presented_shared = 0, renderer::g_frames_shown_shared = 0;
  g_rain_here_at = 0, g_wind_here_at = 0;
  g_main_eye_at = 0;
  held::g_held_any = false, held::g_held_have[0] = held::g_held_have[1] = false;
  probe::g_probe.asked = probe::g_probe.answered = false, probe::g_probe.id = probe::g_probe.answer_id = 0;
  probe::g_camera_ground = probe::CameraGroundAnswer{};
  christmas::g_server_on = false, christmas::g_clears = 0, christmas::g_event_snow_at = {};
  ice::SetFrozenIce(nullptr, 0, 0, 0.0f, 0.0f, 0.0f, 0.0f);
  decal::SetGroundDecal(nullptr);
  rings::g_count = 0, rings::g_drawn_at = 0;
  boss::g_scene = BossScene{}, boss::g_scene_at = {}, boss::g_quake_start = -1e9, boss::g_quake_length = 0.0;
  boss::g_quake_strength = 0.0f, boss::g_boss_round_at = 0, boss::g_present_round_at = 0;
  comfort::SetColourFilter(nullptr);
  show::SetSkyDisco(Disco{});
}
}  // namespace test
'''


def part_settings():
    result = subprocess.run([sys.executable, '-I', str(API / 'settings.py'), '--check'])
    return result.returncode == 0


def part_names():
    return subprocess.run([sys.executable, '-I', str(HERE / 'names.py')]).returncode == 0


def part_rules(reborn, rounds, seeds):
    include = reborn / NXR / 'include'
    out = ROOT / 'build' / 'api_test'
    out.mkdir(parents=True, exist_ok=True)
    (out / 'nxr_api.cc').write_text(nxr_source(reborn), encoding='utf-8')
    cxx = clang()
    ours = ['-std=c++20', '-O2', '-Wall', '-Wextra', '-Werror', '-Wno-missing-field-initializers', '-Wno-invalid-offsetof',
            '-I' + str(include)]
    theirs = ['-std=c++20', '-O2', '-w', '-I' + str(include)]
    objects = []
    for source, flags in ((out / 'nxr_api.cc', theirs), (API / 'api.cpp', ours), (HERE / 'test_api.cpp', ours)):
        obj = out / (source.stem + '.o')
        result = subprocess.run([cxx, '-c', str(source), '-o', str(obj)] + flags, capture_output=True, text=True)
        if result.returncode:
            sys.stderr.write(result.stdout + result.stderr)
            print('run.py: rules: %s does not compile' % source.name)
            return False
        objects.append(str(obj))
    exe = out / ('test_api' + ('.exe' if os.name == 'nt' else ''))
    result = subprocess.run([cxx, '-o', str(exe)] + objects, capture_output=True, text=True)
    if result.returncode:
        sys.stderr.write(result.stdout + result.stderr)
        print('run.py: rules: the link failed')
        return False
    failed = 0
    for seed in seeds:
        result = subprocess.run([str(exe), '--seed', str(seed), '--rounds', str(rounds)])
        failed += result.returncode != 0
    print('run.py: rules: %s' % ('every seed passed' if not failed else '%d seeds failed' % failed))
    return failed == 0


def compdb(reborn):
    build = reborn / BUILD
    ninja = shutil.which('ninja')
    if not ninja or not (build / 'build.ninja').exists():
        return None, 'ninja or %s/build.ninja is missing' % build
    result = subprocess.run([ninja, '-C', str(build), '-t', 'compdb', RULE], capture_output=True, text=True)
    if result.returncode:
        return None, 'ninja -t compdb failed: %s' % result.stderr[:500]
    entries = [e for e in json.loads(result.stdout) if '/bf/src/' in e['file'].replace('\\', '/')]
    return entries, None


def syntax_only(command, nxr_include, ours, release):
    """The compile command (its text, as ninja gives it) as a syntax check, with our include folder in place of
    NativeXRenderer's when ours is set, and with no BF_DEV_TOOLS when release is set."""
    out = re.sub(r' -o \S+| -MD| -MT \S+| -MF \S+', '', command)
    out = out.replace(' -c ', ' -fsyntax-only ')
    if release:
        out = out.replace(' -DBF_DEV_TOOLS=1', '')
    if ours:
        # Ninja quotes a path with a space in it.
        flag = next((f for f in (' -I' + nxr_include + ' ', ' ' + include_flag(nxr_include) + ' ') if f in out), None)
        if not flag:
            raise SystemExit('run.py: NativeXRenderer\'s include folder is not in a compile command')
        out = out.replace(flag, ' ' + ' '.join(include_flag(p) for p in ours) + ' ')
    return out


def include_flag(folder):
    return '-I"%s"' % str(folder).replace('\\', '/')


def with_first_include(command, folder):
    """The command with `folder` as its first include folder."""
    at = command.find(' -I')
    return command[:at] + ' ' + include_flag(folder) + command[at:]


def msvc_environment():
    """On Windows, the environment of Visual Studio's vcvars64.bat, as Reborn's build.bat starts its build (the
    compiler finds Microsoft's library and the Windows SDK through it). (None, why) where it cannot be had."""
    if os.name != 'nt':
        return dict(os.environ), None
    base = os.environ.get('ProgramFiles(x86)') or r'C:\Program Files (x86)'
    vswhere = os.path.join(base, 'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    if not os.path.exists(vswhere):
        return None, 'vswhere.exe is not at %s' % vswhere
    found = subprocess.run([vswhere, '-latest', '-products', '*', '-property', 'installationPath'],
                           capture_output=True, text=True).stdout.strip().splitlines()
    if not found:
        return None, 'vswhere found no Visual Studio'
    vcvars = os.path.join(found[0].strip(), 'VC', 'Auxiliary', 'Build', 'vcvars64.bat')
    if not os.path.exists(vcvars):
        return None, '%s is missing' % vcvars
    result = subprocess.run('cmd /d /c call "%s" >nul && set' % vcvars, capture_output=True, text=True)
    if result.returncode:
        return None, 'vcvars64.bat failed'
    env = {}
    for line in result.stdout.splitlines():
        key, sep, value = line.partition('=')
        if sep and key:
            env[key] = value
    return env, None


def run_one(args):
    command, cwd, env = args
    if os.name != 'nt':
        command = shlex.split(command)
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, env=env)
    return result.returncode, (result.stderr or result.stdout)


def part_reborn(reborn, jobs):
    entries, why = compdb(reborn)
    if entries is None:
        print('run.py: reborn: skipped: %s' % why)
        return True
    env, why = msvc_environment()
    if env is None:
        print('run.py: reborn: skipped: %s' % why)
        return True
    nxr_include = str(reborn / NXR / 'include').replace('\\', '/')
    ours = (API / 'include',)
    # Our two files of the layer, compiled as Reborn's files are.
    template = next(e for e in entries if e['file'].endswith('/fov.cpp'))
    extra = []
    for name in ('settings.cpp', 'compat.cpp'):
        extra.append({'file': str(API / name).replace('\\', '/'), 'directory': template['directory'],
                      'command': template['command'].replace(template['file'], str(API / name).replace('\\', '/'))})
    jobs_list, labels = [], []
    for variant in ('dev', 'release'):
        release = variant == 'release'
        for e in entries:
            jobs_list.append((syntax_only(e['command'], nxr_include, None, release), e['directory'], env))
            labels.append(('nxr', variant, e['file']))
            jobs_list.append((syntax_only(e['command'], nxr_include, ours, release), e['directory'], env))
            labels.append(('ours', variant, e['file']))
        for e in extra:
            command = syntax_only(e['command'], nxr_include, ours, release)
            jobs_list.append((command, e['directory'], env))
            labels.append(('rex', variant, e['file']))
            jobs_list.append((with_first_include(command, ROOT / 'port' / 'reborn' / 'include'), e['directory'], env))
            labels.append(('layer', variant, e['file']))
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        results = list(pool.map(run_one, jobs_list))
    by = {}
    for label, (code, text) in zip(labels, results):
        by[label] = (code, text)
    bad_nxr = [k for k, v in by.items() if k[0] == 'nxr' and v[0]]
    failed = 0
    for (kind, variant, name), (code, text) in sorted(by.items()):
        if kind == 'nxr' or not code:
            continue
        if kind == 'ours' and ('nxr', variant, name) in bad_nxr:
            continue
        failed += 1
        print('FAIL %s %s %s\n%s' % (kind, variant, os.path.basename(name), text[:3000]))
    for kind, variant, name in bad_nxr:
        print('note: %s (%s) does not compile with NativeXRenderer\'s own folder either' % (os.path.basename(name),
                                                                                          variant))
    count = len(entries)
    print('run.py: reborn: %d files of Reborn\'s src, developer and release flags: %d failures with our API (%d '
          'already failing with NativeXRenderer\'s); settings.cpp and compat.cpp on ReXGlue\'s and our layer\'s '
          'headers' % (count, failed, len(bad_nxr)))
    return failed == 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--part', action='append', choices=('settings', 'names', 'rules', 'reborn'))
    parser.add_argument('--rounds', type=int, default=3000)
    parser.add_argument('--seed', type=int, action='append')
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    reborn = Path(bflib.main_root()) / 'local' / 'reborn-0814'
    if not (reborn / NXR / 'src' / 'diag.cpp').exists():
        sys.exit('run.py: NativeXRenderer 0.4.8.14 is not in %s' % reborn)
    parts = args.part or ['settings', 'names', 'rules', 'reborn']
    if os.name != 'nt' and not args.part:
        parts.remove('reborn')
        print("run.py: reborn: left out, it takes the original's own compile commands, which are those of its build for Windows")
    ok = True
    if 'settings' in parts:
        ok &= part_settings()
    if 'names' in parts:
        ok &= part_names()
    if 'rules' in parts:
        ok &= part_rules(reborn, args.rounds, args.seed or [1, 2, 3])
    if 'reborn' in parts:
        ok &= part_reborn(reborn, args.jobs)
    print('run.py: %s' % ('passed' if ok else 'FAILED'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
