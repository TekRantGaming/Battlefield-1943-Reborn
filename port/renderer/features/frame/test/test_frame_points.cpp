// The test of the frame points (task T-0046): our classify_resolve, destination_guest_bytes and zero_resolve against
// NativeXRenderer's own CaptureResolve, ResolveGuestBytes and the tests of ExecuteResolve (reference_frame_points.h),
// on random Resolve calls over random guest memory, with Battlefield 1943's profile and with random profiles.
//
// Usage: test_frame_points --seed N --rounds N
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "../frame_points.h"
#include "reference_frame_points.h"

namespace {

using namespace bf::render::features;

uint64_t g_checks = 0, g_failures = 0;

bool expect(bool ok, const char* what, uint64_t round) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 12) std::printf("FAIL round %llu: %s\n", (unsigned long long)round, what);
  }
  return ok;
}

constexpr uint32_t kVirtOrigin = 0x40000000;
constexpr uint32_t kVirtSize = 1u << 16;
constexpr uint64_t kPhysSize = uint64_t(24) << 20;   // destinations below 16 MB, at most 1 MB written past them
constexpr uint32_t kTextureObject = kVirtOrigin + 0x1000;
constexpr uint32_t kSourceRect = kVirtOrigin + 0x2000;
constexpr uint32_t kDestPoint = kVirtOrigin + 0x3000;
constexpr uint32_t kColor = kVirtOrigin + 0x4000;

void store32(std::vector<uint8_t>& virt, uint32_t address, uint32_t value) {
  uint8_t* p = virt.data() + (address - kVirtOrigin);
  p[0] = uint8_t(value >> 24), p[1] = uint8_t(value >> 16), p[2] = uint8_t(value >> 8), p[3] = uint8_t(value);
}

struct Rng {
  std::mt19937_64 engine;
  explicit Rng(uint64_t seed) : engine(seed) {}
  uint32_t u32() { return uint32_t(engine()); }
  uint32_t below(uint32_t n) { return n ? u32() % n : 0; }
  bool chance(uint32_t percent) { return below(100) < percent; }
};

constexpr uint32_t kScene = 0x82586834, kAo = 0x825868A4;

uint32_t pick_caller(Rng& rng) {
  static const uint32_t kPool[] = {0, kScene, kAo, 0x825F00F8, 0x825EF498, 0x82172F10};
  return rng.chance(85) ? kPool[rng.below(6)] : rng.u32();
}

void random_profile(Rng& rng, FrameProfile& ours, ref_frame::Profile& ref) {
  if (rng.chance(50)) {
    ours = bf1943_profile();
  } else {
    ours = FrameProfile{};
    static const uint32_t kSizes[][2] = {{1280, 720}, {64, 64}, {1920, 1080}};
    const uint32_t s = rng.below(3);
    ours.output_width = kSizes[s][0];
    ours.output_height = kSizes[s][1];
    ours.scene_resolve_caller = pick_caller(rng);
    ours.scene_resolve_outer_caller = rng.chance(50) ? 0 : pick_caller(rng);
    ours.upscale_resolve_caller = pick_caller(rng);
    ours.ao_resolve_caller = pick_caller(rng);
    for (ZeroedResolve& z : ours.zeroed_resolves) {
      if (rng.chance(40)) continue;
      z.caller = pick_caller(rng);
      z.outer_caller = rng.chance(60) ? 0 : pick_caller(rng);
      z.width = rng.chance(30) ? 0 : (rng.chance(70) ? 64 : 1 + rng.below(128));
      z.height = rng.chance(30) ? 0 : (rng.chance(70) ? 64 : 1 + rng.below(128));
      z.format = rng.chance(30) ? -1 : int32_t(rng.chance(70) ? 6 : rng.below(64));
    }
  }
  ref.output_width = ours.output_width;
  ref.output_height = ours.output_height;
  ref.scene_resolve_caller = ours.scene_resolve_caller;
  ref.scene_resolve_outer_caller = ours.scene_resolve_outer_caller;
  ref.upscale_resolve_caller = ours.upscale_resolve_caller;
  ref.ao_resolve_caller = ours.ao_resolve_caller;
  for (int i = 0; i < 4; ++i) {
    const ZeroedResolve& z = ours.zeroed_resolves[i];
    ref.zeroed[i] = {z.caller, z.outer_caller, z.width, z.height, z.format};
  }
}

ref_frame::Surface random_surface(Rng& rng, bool depth, const FrameProfile& profile) {
  ref_frame::Surface s;
  if (rng.chance(20)) return s;
  s.object = kVirtOrigin + 0x8000 + rng.below(0x1000) * 4 + 4;
  s.depth = depth;
  const uint32_t pick = rng.below(4);
  s.width = pick == 0 ? profile.output_width : pick == 1 ? 64 : 1 + rng.below(2048);
  s.height = pick == 0 ? profile.output_height : pick == 1 ? 64 : 1 + rng.below(2048);
  if (rng.chance(10)) s.width = profile.output_width;  // one side right only
  return s;
}

// A destination's fetch constant: sizes near the profile's (the output, 64 x 64) or random, a base below 16 MB.
void random_fetch(Rng& rng, const FrameProfile& profile, uint32_t (&fetch)[6]) {
  uint32_t width, height;
  const uint32_t pick = rng.below(10);
  if (pick < 4) {
    width = 64, height = 64;
  } else if (pick < 6) {
    width = profile.output_width, height = profile.output_height;
  } else if (pick < 9) {
    width = 1 + rng.below(160), height = 1 + rng.below(160);
  } else {
    width = 1 + rng.below(2048), height = 1 + rng.below(2048);
  }
  const uint32_t slices = rng.chance(85) ? 1 : 1 + rng.below(6);
  const uint32_t format = rng.chance(50) ? 6 : rng.below(64);
  const uint32_t base = rng.below(16u << 20) & 0xFFFFF000u;
  const uint32_t physical_tag = rng.chance(50) ? 0 : 0xA0000000u;  // a CPU address of physical memory, or none
  fetch[0] = rng.u32() & 0x7FFFFFFF;
  if (rng.chance(50)) fetch[0] |= 0x80000000u;
  fetch[1] = (physical_tag | base) | (rng.u32() & 0xFC0) | format;
  fetch[2] = (width - 1) | (height - 1) << 13 | (slices - 1) << 26;
  fetch[3] = rng.u32();
  fetch[4] = rng.u32();
  fetch[5] = rng.u32();
  if (rng.chance(75)) fetch[5] = (fetch[5] & ~(3u << 9)) | (1u << 9);  // mostly 2D, else any dimension
}

void fill_destination(Rng& rng, uint8_t* a, uint8_t* b, uint32_t bytes) {
  std::memset(a, 0, bytes);
  if (rng.chance(50)) {
    const uint32_t count = 1 + rng.below(64);
    for (uint32_t i = 0; i < count; ++i) a[rng.below(bytes)] = uint8_t(1 + rng.below(255));
  }
  std::memcpy(b, a, bytes);
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1, rounds = 20000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
    if (!std::strcmp(argv[i], "--rounds")) rounds = std::strtoull(argv[i + 1], nullptr, 10);
  }
  Rng rng(seed);
  std::vector<uint8_t> virt(kVirtSize);
  std::vector<uint8_t> ref_phys(kPhysSize), our_phys(kPhysSize);
  uint64_t one_bit_rounds = 0, zeroed_calls = 0, zeroed_changed = 0, scene_copies = 0, upscales = 0, ao_points = 0;
  uint64_t outer_needed = 0;

  // Battlefield 1943's profile asks for no outer return address (OnEnter's `outer`).
  expect(!needs_outer_caller(bf1943_profile()), "bf1943 needs no outer caller", 0);

  for (uint64_t round = 0; round < rounds; ++round) {
    FrameProfile profile;
    ref_frame::Profile ref_profile;
    random_profile(rng, profile, ref_profile);
    ref_frame::set_profile(ref_profile);
    if (needs_outer_caller(profile)) ++outer_needed;

    ref_frame::Surface bound[5];
    for (int i = 0; i < 5; ++i) bound[i] = random_surface(rng, i == 4, profile);
    ref_frame::set_bound(bound);

    uint32_t r[8] = {};
    r[0] = kVirtOrigin + 0x100;  // the device: ReadBoundSurface's stand in does not read it
    r[1] = rng.u32() & 0x3FF;    // flags: the surface index in bits 0 to 2, the clears 0x100 and 0x200
    r[2] = rng.chance(50) ? kSourceRect : 0;
    r[3] = rng.chance(85) ? kTextureObject : 0;
    r[4] = rng.chance(50) ? kDestPoint : 0;
    r[5] = rng.chance(80) ? 0 : rng.below(4);  // level
    r[6] = rng.chance(80) ? 0 : rng.below(6);  // slice
    r[7] = rng.chance(50) ? kColor : 0;
    for (uint32_t i = 0; i < kVirtSize; i += 4) store32(virt, kVirtOrigin + i, rng.u32());
    uint32_t fetch[6];
    random_fetch(rng, profile, fetch);
    for (int i = 0; i < 6; ++i) store32(virt, kTextureObject + 28 + 4 * uint32_t(i), fetch[i]);

    const uint32_t lr = rng.chance(70) ? (rng.chance(50) ? kScene : kAo) : pick_caller(rng);
    const uint32_t outer_lr = rng.chance(50) ? 0 : pick_caller(rng);

    // The destination's guest bytes, filled the same on both sides (at most 1 MB and 64 KB past it).
    const ResolveDestination dest = resolve_destination(fetch);
    const uint32_t our_bytes = destination_guest_bytes(dest, fetch);
    uint32_t span = 0;
    if (r[3] && dest.flat) {
      span = std::min<uint32_t>(our_bytes, 1u << 20) + (64u << 10);
      span = uint32_t(std::min<uint64_t>(span, kPhysSize - dest.address));
      fill_destination(rng, ref_phys.data() + dest.address, our_phys.data() + dest.address, span);
    }

    // NativeXRenderer.
    ref_frame::set_memory(virt.data(), kVirtOrigin, kVirtSize, ref_phys.data(), kPhysSize);
    const ref_frame::Captured captured = ref_frame::capture_resolve(r, lr, outer_lr);

    // Ours: the call as the glue would give it.
    ResolveCall call;
    call.caller = lr;
    call.outer_caller = outer_lr;
    const ref_frame::Surface& surface = bound[std::min<uint32_t>(r[1] & 7, 4)];
    call.surface_bound = surface.object != 0;
    call.surface_depth = surface.depth;
    call.surface_width = surface.width;
    call.surface_height = surface.height;
    call.has_texture = r[3] != 0;
    if (call.has_texture)
      for (int i = 0; i < 6; ++i) call.fetch[i] = fetch[i];
    call.level = r[5];
    call.slice = r[6];
    const ResolvePoints points = classify_resolve(profile, call);
    const uint32_t changed = zero_resolve(points, call.fetch, our_phys.data(), kPhysSize);

    expect(points.scene_caller == captured.scene_caller, "scene_caller", round);
    expect(call.has_texture == captured.has_texture, "has_texture", round);
    if (call.has_texture) expect(std::memcmp(call.fetch, captured.fetch, sizeof(fetch)) == 0, "fetch words", round);
    expect(points.upscale_point == ref_frame::upscale_point(lr, surface), "upscale_point", round);
    expect(points.ao_point == ref_frame::ao_point(lr, surface), "ao_point", round);
    expect(points.ao_caller_depth == ref_frame::ao_caller_depth(lr, surface), "ao_caller_depth", round);
    expect(points.scene_copy == ref_frame::scene_copy(captured.scene_caller, captured.has_texture, fetch, r[5], r[6]),
           "scene_copy", round);
    // Formats 0 and 1 (k_1_REVERSE, k_1) have 0 bytes per block in the SDK's table, whose layout then takes the log2
    // of 0 (resources/test/test_resources.cpp skips them for that). No resolve goes to them; they are counted apart.
    const bool one_bit = dest.format < 2;
    if (call.has_texture && dest.flat && one_bit) {
      one_bit_rounds += 1;
    } else if (call.has_texture && dest.flat) {
      const uint32_t ref_bytes = ref_frame::resolve_guest_bytes(fetch[0], fetch[5], dest.format, dest.width,
                                                                dest.height, dest.slices, dest.cube);
      if (!expect(our_bytes == ref_bytes, "destination_guest_bytes", round) && g_failures <= 12)
        std::printf("  ours %u, NativeXRenderer's %u: format %u, %ux%u, slices %u, cube %d, fetch0 %08X, fetch5 %08X\n",
                    our_bytes, ref_bytes, dest.format, dest.width, dest.height, dest.slices, int(dest.cube), fetch[0],
                    fetch[5]);
    }
    if (span && !one_bit) {
      const bool same = std::memcmp(ref_phys.data() + dest.address, our_phys.data() + dest.address, span) == 0;
      if (!expect(same, "guest memory after D165", round) && g_failures <= 12)
        std::printf("  zeroed %d, our bytes %u, changed %u, format %u, %ux%u\n", int(points.zeroed), our_bytes,
                    changed, dest.format, dest.width, dest.height);
    }
    if (span) {
      std::memset(ref_phys.data() + dest.address, 0, span);
      std::memset(our_phys.data() + dest.address, 0, span);
    }
    zeroed_calls += points.zeroed;
    zeroed_changed += changed != 0;
    scene_copies += points.scene_copy;
    upscales += points.upscale_point;
    ao_points += points.ao_point;
  }
  std::printf("seed %llu: %llu rounds, %llu checks, %llu failures; zeroed %llu (memory changed %llu), scene copies "
              "%llu, upscale points %llu, AO points %llu, profiles with an outer caller %llu, one bit formats not "
              "compared %llu\n",
              (unsigned long long)seed, (unsigned long long)rounds, (unsigned long long)g_checks,
              (unsigned long long)g_failures, (unsigned long long)zeroed_calls, (unsigned long long)zeroed_changed,
              (unsigned long long)scene_copies, (unsigned long long)upscales, (unsigned long long)ao_points,
              (unsigned long long)outer_needed, (unsigned long long)one_bit_rounds);
  return g_failures ? 1 : 0;
}
