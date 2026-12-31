// The rules of NativeXRenderer 0.4.8.7 that task T-0245 brings to the draw, checked by worked cases and by their
// own properties. No GPU: ground_shaders.h (D241, D263, D264), the nan_clip bit of the modification (N16),
// alpha_to_coverage_setting (N08), compile_threads (D135, D257, D262) and Geometry::memory_parts (N07).
// And how quickly the light of the particles may change (particle_light.h), a rule of our own.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "../src/geometry.h"
#include "../src/ground_shaders.h"
#include "../src/host_draw.h"
#include "../src/particle_light.h"
#include "../src/pipeline_state.h"
#include "../src/pipelines.h"

using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    std::printf("FAIL %s\n", what);
  }
}

void test_ground_list() {
  const size_t count = std::size(kGroundShaders);
  expect(count == 330, "330 ground shaders, as bf_ground.inc");
  bool sorted = true, kinds = true;
  for (size_t i = 0; i < count; ++i) {
    if (i && !(kGroundShaders[i - 1].hash < kGroundShaders[i].hash)) sorted = false;
    if (kGroundShaders[i].kind != 1 && kGroundShaders[i].kind != 2) kinds = false;
    // The tyre track pass is in the list as the terrain's; GroundKind answers 2 for it (D243).
    const uint64_t h = kGroundShaders[i].hash;
    const bool tyre = h == 0x0365AC9437C0240Eull || h == 0x0A7847F161DA00A7ull;
    expect(ground_kind(h) == (tyre ? 2 : kGroundShaders[i].kind), "each shader of the list has its kind");
    expect(quad_predication(kGroundShaders[i].hash), "each ground shader is predicated by quad");
    expect(!quad_predication(kGroundShaders[i].hash, false), "and none with the switch off");
  }
  expect(sorted, "the list is sorted and has no hash twice");
  expect(kinds, "kinds are 1 or 2");
  expect(ground_kind(0x0365AC9437C0240Eull) == 2 && ground_kind(0x0A7847F161DA00A7ull) == 2,
         "the tyre track pass counts as a patch's");
  expect(ground_kind(kWakeFarTerrain) == 0 && quad_predication(kWakeFarTerrain),
         "Wake Island's far terrain: not in the list, predicated");
  expect(ground_kind(0) == 0 && ground_kind(~0ull) == 0 && !quad_predication(1), "other shaders are not the ground's");
}

void test_partition_overlap() {
  // A worked case: 0.2 to 0.6, k 0.005.
  float z[4] = {0.2f, 0.6f, 1.0f, 0.0f};
  partition_overlap(z, true);
  expect(std::abs(z[0] - 0.199f) < 1e-6f && std::abs(z[1] - 0.603f) < 1e-6f, "the ends move out by k times their value");
  expect(std::abs(z[2] - 1.0f / 1.01f) < 1e-6f && std::abs(z[3] - 0.0025f / 1.01f) < 1e-6f, "the NDC z follows");
  // No change: no depth write, k 0, an empty range, both ends at 0 and 1.
  const float base[4] = {0.3f, 0.7f, 0.5f, 0.25f};
  auto same = [&](bool write, float k, float a, float b) {
    float t[4] = {a, b, base[2], base[3]};
    partition_overlap(t, write, k);
    return t[0] == a && t[1] == b && t[2] == base[2] && t[3] == base[3];
  };
  expect(same(false, kPartitionOverlap, 0.3f, 0.7f), "no change without a depth write");
  expect(same(true, 0.0f, 0.3f, 0.7f), "no change with k 0");
  expect(same(true, kPartitionOverlap, 0.5f, 0.5f), "no change for an empty range");
  expect(same(true, kPartitionOverlap, 0.0f, 1.0f), "no change for the whole range");
  // Any range: a pixel's depth stays where it was, and the range only grows.
  std::mt19937 rng(7);
  std::uniform_real_distribution<float> u(0.0f, 1.0f);
  for (int i = 0; i < 10000; ++i) {
    float a = u(rng), b = u(rng);
    if (i % 3 == 0) std::swap(a, b);  // reversed ranges too
    const float s = u(rng) * 2.0f - 1.0f, o = u(rng);
    float t[4] = {a, b, s, o};
    partition_overlap(t, true);
    const float ndc = u(rng) * 2.0f - 1.0f;
    const float before = a + (ndc * s + o) * (b - a), after = t[0] + (ndc * t[2] + t[3]) * (t[1] - t[0]);
    const bool clamped = t[0] == 0.0f || t[0] == 1.0f || t[1] == 0.0f || t[1] == 1.0f;
    if (!clamped) expect(std::abs(before - after) < 2e-5f, "the depth of a pixel is kept");
    expect(std::abs(t[1] - t[0]) >= std::abs(b - a) - 1e-7f, "the range grows");
  }
}

struct Binding {
  uint32_t fetch_constant;
};

void test_terrain() {
  uint32_t fetch[32][6] = {};
  auto texture = [&](uint32_t c, uint32_t format, uint32_t width, uint32_t dimension) {
    std::memset(fetch[c], 0, sizeof(fetch[c]));
    fetch[c][0] = 2;
    fetch[c][1] = format;
    fetch[c][2] = width - 1;
    fetch[c][5] = dimension << 9;
  };
  texture(3, 24, 1024, 1);
  const std::vector<Binding> one = {{3}}, twice = {{3}, {3}}, two = {{3}, {4}}, none = {};
  expect(terrain_height_binding(one, fetch), "a 16 bit 2D texture 1024 wide is the heightmap");
  expect(terrain_height_binding(twice, fetch), "bound twice by the translator");
  expect(!terrain_height_binding(two, fetch), "two fetch constants: not the terrain's");
  expect(!terrain_height_binding(none, fetch), "no texture: not the terrain's");
  texture(3, 30, 2048, 1);
  expect(terrain_height_binding(one, fetch), "k_16_FLOAT");
  texture(3, 24, 1023, 1);
  expect(!terrain_height_binding(one, fetch), "1023 wide is too small");
  texture(3, 26, 1024, 1);
  expect(!terrain_height_binding(one, fetch), "another format");
  texture(3, 24, 1024, 2);
  expect(!terrain_height_binding(one, fetch), "a 3D texture");
  fetch[3][0] = 3;
  expect(!terrain_height_binding(one, fetch), "a vertex fetch constant");

  const uint64_t ground = kGroundShaders[0].hash;
  expect(terrain_overlap(true, true, false, true, false, 0), "the terrain by its heightmap");
  expect(terrain_overlap(true, true, false, false, true, ground), "a patch by its pixel shader");
  expect(!terrain_overlap(true, true, false, false, false, ground), "no pixel shader, no heightmap");
  expect(!terrain_overlap(true, true, true, true, true, ground), "blended draws do not overlap");
  expect(!terrain_overlap(true, false, false, true, true, ground), "draws that do not write depth do not");
  expect(!terrain_overlap(false, true, false, true, true, ground), "nor those without a depth test");
  expect(!terrain_overlap(true, true, false, false, true, 1), "nor other pixel shaders");
}

void test_settings() {
  expect(kVertexNanClip == (1ull << 38), "nan_clip is bit 38 of the modification (SDK 0.12)");
  DrawOptions options;
  expect(!options.nan_clip && options.partition_overlap == kPartitionOverlap, "the draw's defaults");
  DrawCaps caps;
  expect(caps.alpha_to_coverage_blend_msaa && caps.alpha_to_coverage_blend_one, "blend by default (N08)");
  struct Case {
    const char* value;
    bool msaa, one;
  } cases[] = {{nullptr, true, true}, {"blend", true, true}, {"msaa", true, false}, {"dither", false, false},
               {"anything", true, false}};
  for (const Case& c : cases) {
    DrawCaps t;
    t.alpha_to_coverage_blend_msaa = !c.msaa;
    t.alpha_to_coverage_blend_one = !c.one;
    alpha_to_coverage_setting(c.value, t);
    expect(t.alpha_to_coverage_blend_msaa == c.msaa && t.alpha_to_coverage_blend_one == c.one,
           "native_x_renderer_alpha_to_coverage read as DrawPath::Initialize");
  }
}

void test_threads() {
  ThreadFacts f;
  f.processors = f.hardware = 12;
  expect(compile_threads(0, kCompileThreadsApu, f) == 10, "the processors less two");
  f.processors = 2;
  expect(compile_threads(0, kCompileThreadsApu, f) == 2, "never more than the processors, where NativeXRenderer has 4");
  f.processors = 5;
  expect(compile_threads(0, kCompileThreadsApu, f) == 4, "at least 4 where there are so many");
  f.processors = f.hardware = 32;
  expect(compile_threads(0, kCompileThreadsApu, f) == 16, "at most 16");
  f.processors = 6;
  expect(compile_threads(0, kCompileThreadsApu, f) == 4, "counted from the affinity, not the machine");
  expect(compile_threads(-1, kCompileThreadsApu, f) == 32, "below 0: the limit");
  expect(compile_threads(40, kCompileThreadsApu, f) == 32, "never more than the hardware threads");
  f.available_memory = 3ull << 30;
  expect(compile_thread_limit(f) == 4, "one per 512 MB beyond 1 GB");
  expect(compile_threads(-1, kCompileThreadsApu, f) == 4 && compile_threads(12, kCompileThreadsApu, f) == 4,
         "the memory limits any count");
  f.available_memory = 1ull << 29;
  expect(compile_thread_limit(f) == 1, "at least one");
  f.available_memory = 0;
  f.processors = f.hardware = 16;
  f.integrated_gpu = true;
  expect(compile_threads(0, kCompileThreadsApu, f) == 14, "an integrated GPU without a battery keeps the count");
  f.battery = true;
  expect(compile_threads(0, kCompileThreadsApu, f) == 6, "D257: 6 on an APU with a battery");
  expect(compile_threads(0, 0, f) == 14, "apu_cap 0: no cap");
  expect(compile_threads(8, kCompileThreadsApu, f) == 8, "a count asked for is not capped");
  f.integrated_gpu = false;
  expect(compile_threads(0, kCompileThreadsApu, f) == 14, "a discrete GPU on a laptop keeps the count");
  f.processors = f.hardware = 4;
  f.integrated_gpu = true;
  expect(compile_threads(0, kCompileThreadsApu, f) == 4, "the cap only lowers the count");
}

void test_memory_parts() {
  const VkDeviceSize mb = VkDeviceSize(1) << 20;
  expect(Geometry::memory_parts(4096 * mb) == 1 && Geometry::memory_parts(512 * mb) == 1, "one buffer from 512 MB");
  expect(Geometry::memory_parts(511 * mb) == 2 && Geometry::memory_parts(256 * mb) == 2, "two from 256 MB");
  expect(Geometry::memory_parts(255 * mb) == 4 && Geometry::memory_parts(128 * mb) == 4, "else four");
}

void test_particle_light() {
  using Seconds = std::chrono::duration<double>;
  const auto about = [](float a, double b) { return std::abs(double(a) - b) < 1e-5; };
  expect(about(ParticleLight::kept_after(1.0 / 30), 0.8), "a thirtieth of a second: the game's own 0.8");
  expect(about(ParticleLight::kept_after(1.0 / 60) * ParticleLight::kept_after(1.0 / 60), 0.8), "two halves are one");
  expect(ParticleLight::kept_after(0) == 1.0f && ParticleLight::kept_after(-1) == 1.0f, "no time: all is kept");
  expect(about(ParticleLight::kept_after(0.25), std::pow(0.8, 7.5)) &&
             ParticleLight::kept_after(60) == ParticleLight::kept_after(0.25), "a long stop counts as a quarter of a second");

  // At any rate the light has gone the same way after the same time.
  for (const int rate : {30, 60, 144, 240, 500}) {
    ParticleLight light;
    ParticleLight::Clock::time_point now{};
    double value = 1.0;
    expect(light.kept(0, now) == ParticleLight::kKept, "the first light: the game's own");
    for (int frame = 1; frame <= rate / 10 * 10; ++frame) {
      now += std::chrono::duration_cast<ParticleLight::Clock::duration>(Seconds(1.0 / rate));
      const float kept = light.kept(uint64_t(frame), now);
      expect(light.kept(uint64_t(frame), now + std::chrono::milliseconds(1)) == kept, "one value for all draws of a frame");
      value *= kept;
    }
    expect(std::abs(value - std::pow(0.8, 30.0 * (rate / 10 * 10) / rate)) < 1e-3, "the same way in the same time");
  }

  // Into the packed constants.
  bf_shaders::ShaderAnalysis a;
  a.float_bitmap[0] = 0x5;                                        // 0, 2
  a.float_bitmap[3] = 1ull << (246 - 192) | 1ull << (250 - 192);  // the two
  a.float_count = 4;
  const auto fill = [](float (&c)[16], float of_look, float of_before) {
    for (int i = 0; i < 16; ++i) c[i] = float(i);
    c[4 * 2 + 3] = of_look, c[4 * 3 + 3] = of_before;
  };
  float c[16], before[16];
  fill(c, 0.025f, 0.8f);
  std::memcpy(before, c, sizeof(c));
  expect(ParticleLight::put(a, 0.92f, reinterpret_cast<uint32_t*>(c)), "the shader's own numbers are found");
  expect(c[15] == 0.92f && about(c[11], 0.01), "kept, and an eighth of the rest for each look");
  before[11] = c[11], before[15] = c[15];
  expect(!std::memcmp(c, before, sizeof(c)), "nothing else changes");
  fill(c, 0.03f, 0.8f);
  std::memcpy(before, c, sizeof(c));
  expect(!ParticleLight::put(a, 0.92f, reinterpret_cast<uint32_t*>(c)) && !std::memcmp(c, before, sizeof(c)),
         "other numbers stay as they are");
  a.float_bitmap[3] = 1ull << (246 - 192);
  fill(c, 0.025f, 0.8f);
  std::memcpy(before, c, sizeof(c));
  expect(!ParticleLight::put(a, 0.92f, reinterpret_cast<uint32_t*>(c)) && !std::memcmp(c, before, sizeof(c)),
         "a shader that does not read both is left alone");
}

}  // namespace

int main() {
  test_ground_list();
  test_partition_overlap();
  test_terrain();
  test_settings();
  test_threads();
  test_memory_parts();
  test_particle_light();
  std::printf("test_rules: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
