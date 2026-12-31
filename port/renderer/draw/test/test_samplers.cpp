// The test of the samplers of a draw (task T-0041, item 4): ours (src/samplers.cpp) against NativeXRenderer's own
// FindSampler and DiligentCore's own SamplerVkImpl (nxr_samplers.cc, taken from local/ by run.py).
//
// On the CPU, for random fetch constants, shader bindings, biases, the point flag, the anisotropic override and the
// device's anisotropy limit:
// - each call alone (NativeXRenderer's map emptied first): our VkSamplerCreateInfo must equal DiligentCore's, field
//   for field and floats bit for bit;
// - runs of calls with the map kept, as in a game: our sampler of a key made first must be NativeXRenderer's, so the
//   keys must split the calls as NativeXRenderer's do (biases closer than 1/256 share one sampler);
// - without the samplerAnisotropy feature: the same, except anisotropy stays off in ours.
// On the GPU (unless --no-gpu): the samplers made on the device through Samplers for runs of calls: each made, one
// sampler for each key, its create info that of NativeXRenderer's sampler for the call.
//
// Usage: test_samplers [--seed N] [--rounds N] [--no-gpu] [--device N]. Exit code 0 when every check passed.
#include "other_card.h"
#include "../src/samplers.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "reference_samplers.h"

using namespace bf::render;
using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

void expect(bool ok, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what);
  }
}

struct Random {
  uint64_t state;
  // The seed is hashed first: seeds next to each other would otherwise give the same stream one step apart.
  explicit Random(uint64_t seed) : state(seed) { state = next(); }
  uint64_t next() {
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t u32() { return uint32_t(next()); }
  uint32_t below(uint32_t n) { return uint32_t(next() % n); }
  bool chance(uint32_t percent) { return below(100) < percent; }
};

uint32_t put(uint32_t word, uint32_t low, uint32_t count, uint32_t value) {
  const uint32_t mask = ((1u << count) - 1) << low;
  return (word & ~mask) | ((value << low) & mask);
}

// A fetch constant biased to what the sampler reads: every dimension, clamp mode, filter, aniso filter and border,
// sizes with and without mips, the pages zero or not (also with only the bits above the 17 page bits set).
void random_fetch(Random& r, uint32_t fetch[6]) {
  for (uint32_t i = 0; i < 6; ++i) fetch[i] = r.u32();
  if (r.chance(70)) fetch[0] = put(fetch[0], 0, 2, 2);  // a texture
  const uint32_t dimension = r.below(4);
  fetch[5] = put(fetch[5], 9, 2, dimension);
  if (r.chance(50)) {
    // Small sizes, so the mip range is cut by the size often.
    const uint32_t w = r.below(4) == 0 ? 0 : r.below(1u << r.below(13));
    const uint32_t h = r.below(4) == 0 ? 0 : r.below(1u << r.below(13));
    if (dimension == 2) {
      fetch[2] = (w & 0x7FF) | (h & 0x7FF) << 11 | r.below(1u << r.below(10)) << 22;
    } else if (dimension == 0) {
      fetch[2] = r.below(1u << r.below(24));
    } else {
      fetch[2] = (w & 0x1FFF) | (h & 0x1FFF) << 13 | (dimension == 3 ? 5u : r.below(64)) << 26;
    }
  }
  auto page = [&](uint32_t word) {
    switch (r.below(4)) {
      case 0:
        return put(word, 12, 20, 0);
      case 1:
        return put(word, 12, 20, (1 + r.below(7)) << 17);  // only bits above the page
      default:
        return word;
    }
  };
  fetch[1] = page(fetch[1]);
  fetch[5] = page(fetch[5]);
  if (r.chance(30)) fetch[4] = put(fetch[4], 2, 4, 0);
  if (r.chance(30)) fetch[4] = put(fetch[4], 6, 4, 15);
}

void random_call(Random& r, ref::SamplerCall& call, bool keep_device) {
  random_fetch(r, call.fetch);
  call.fetch_constant = r.below(32);
  call.mag_filter = r.chance(50) ? 3 : r.below(4);
  call.min_filter = r.chance(50) ? 3 : r.below(4);
  call.mip_filter = r.chance(50) ? 3 : r.below(4);
  call.aniso_filter = r.chance(50) ? 7 : r.below(8);
  switch (r.below(5)) {
    case 0:
    case 1:
      call.lod_bias = 0.0f;
      break;
    case 2: {
      // Near a step of 1/256, on either side, and halfway.
      const float offsets[] = {0.0f, 0.3f, -0.3f, 0.5f, -0.5f, 0.49f, 0.51f};
      const int32_t step = int32_t(r.below(2049)) - 1024;
      call.lod_bias = (float(step) + offsets[r.below(7)]) / 256.0f;
      break;
    }
    default:
      call.lod_bias = (float(r.below(1u << 16)) / 65536.0f - 0.5f) * 8.0f;
      break;
  }
  call.point = r.chance(10);
  if (!keep_device) {
    const int32_t overrides[] = {-1, -1, -1, -2, 0, 1, 2, 3, 4, 5, 6, 7};
    call.anisotropic_override = overrides[r.below(12)];
    // Real devices give 16. Larger limits show the cut of the aniso filter to 16:1.
    const float limits[] = {16.0f, 16.0f, 8.0f, 4.0f, 2.0f, 1.0f, 3.0f, 1.5f, 15.9f, 64.0f, 255.0f};
    call.max_sampler_anisotropy = limits[r.below(11)];
  }
}

SamplerBinding binding_of(const ref::SamplerCall& call) {
  SamplerBinding b;
  b.fetch_constant = call.fetch_constant;
  b.mag_filter = uint8_t(call.mag_filter);
  b.min_filter = uint8_t(call.min_filter);
  b.mip_filter = uint8_t(call.mip_filter);
  b.aniso_filter = uint8_t(call.aniso_filter);
  return b;
}

uint32_t float_bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}

// Ours against DiligentCore's. `anisotropy`: the device has the feature; without it ours keeps anisotropy off.
bool same(const VkSamplerCreateInfo& ours, const ref::SamplerInfo& theirs, bool anisotropy, std::string& what) {
  what.clear();
  auto field = [&](bool ok, const char* name) {
    if (!ok) what += std::string(what.empty() ? "" : ", ") + name;
  };
  field(uint32_t(ours.sType) == theirs.s_type, "sType");
  field((ours.pNext != nullptr) == bool(theirs.has_next), "pNext");
  field(ours.flags == theirs.flags, "flags");
  field(uint32_t(ours.magFilter) == theirs.mag_filter, "magFilter");
  field(uint32_t(ours.minFilter) == theirs.min_filter, "minFilter");
  field(uint32_t(ours.mipmapMode) == theirs.mipmap_mode, "mipmapMode");
  field(uint32_t(ours.addressModeU) == theirs.address_u, "addressModeU");
  field(uint32_t(ours.addressModeV) == theirs.address_v, "addressModeV");
  field(uint32_t(ours.addressModeW) == theirs.address_w, "addressModeW");
  field(float_bits(ours.mipLodBias) == float_bits(theirs.mip_lod_bias), "mipLodBias");
  if (anisotropy) {
    field(ours.anisotropyEnable == theirs.anisotropy_enable, "anisotropyEnable");
    field(float_bits(ours.maxAnisotropy) == float_bits(theirs.max_anisotropy), "maxAnisotropy");
  } else {
    field(ours.anisotropyEnable == VK_FALSE && ours.maxAnisotropy == 0.0f, "anisotropy off without the feature");
  }
  field(ours.compareEnable == theirs.compare_enable, "compareEnable");
  field(uint32_t(ours.compareOp) == theirs.compare_op, "compareOp");
  field(float_bits(ours.minLod) == float_bits(theirs.min_lod), "minLod");
  field(float_bits(ours.maxLod) == float_bits(theirs.max_lod), "maxLod");
  field(uint32_t(ours.borderColor) == theirs.border_color, "borderColor");
  field(ours.unnormalizedCoordinates == theirs.unnormalized, "unnormalizedCoordinates");
  return what.empty();
}

void report(const ref::SamplerCall& call, const std::string& what, const char* where) {
  if (g_failures > 40) return;
  std::printf("  %s: %s; fetch %08X %08X %08X %08X %08X %08X binding %u %u %u %u bias %a point %d override %d "
              "limit %g\n",
              where, what.c_str(), call.fetch[0], call.fetch[1], call.fetch[2], call.fetch[3], call.fetch[4],
              call.fetch[5], call.mag_filter, call.min_filter, call.mip_filter, call.aniso_filter,
              double(call.lod_bias), call.point, call.anisotropic_override, double(call.max_sampler_anisotropy));
}

struct Counts {
  uint64_t alone = 0, kept = 0, shared = 0, no_feature = 0, aniso = 0, point = 0, base_map = 0, border = 0;
  uint64_t forced = 0, gpu = 0, gpu_samplers = 0;
};

void test_cpu(Random& r, uint32_t rounds, Counts& counts) {
  std::string what;
  // Each call alone.
  for (uint32_t i = 0; i < rounds; ++i) {
    ref::SamplerCall call{};
    random_call(r, call, false);
    const bool feature = !r.chance(10);
    ref::reset_samplers();
    const ref::SamplerInfo theirs = ref::nxr_sampler(call, nullptr);
    SamplerLimits limits{feature, call.max_sampler_anisotropy};
    const SamplerChoice ours = choose_sampler(call.fetch, binding_of(call), call.lod_bias, call.point,
                                              call.anisotropic_override, limits);
    const VkSamplerCreateInfo info = sampler_create_info(ours.parameters);
    const bool ok = same(info, theirs, feature, what);
    expect(ok, "a sampler alone");
    if (!ok) report(call, what, "alone");
    ++(feature ? counts.alone : counts.no_feature);
    counts.aniso += theirs.anisotropy_enable != 0;
    counts.point += call.point;
    counts.base_map += float_bits(theirs.max_lod) != float_bits(1000.0f);
    counts.border += theirs.address_u == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    counts.forced += call.anisotropic_override >= 0 && call.anisotropic_override < 6;
  }
  // Runs with the map kept: one device and one override for a run, as in a game.
  const uint32_t runs = std::max<uint32_t>(rounds / 2000, 4);
  for (uint32_t run = 0; run < runs; ++run) {
    ref::reset_samplers();
    std::unordered_map<uint64_t, SamplerParameters> made;
    ref::SamplerCall device_call{};
    random_call(r, device_call, false);
    // Few fetch constants, so that keys repeat with other biases.
    std::vector<ref::SamplerCall> pool(16);
    for (auto& c : pool) random_call(r, c, true);
    for (uint32_t i = 0; i < 2000; ++i) {
      ref::SamplerCall call = pool[r.below(16)];
      if (r.chance(30)) {
        ref::SamplerCall fresh{};
        random_call(r, fresh, true);
        call.lod_bias = fresh.lod_bias;
      }
      if (r.chance(10)) random_call(r, call, true);
      call.anisotropic_override = device_call.anisotropic_override;
      call.max_sampler_anisotropy = device_call.max_sampler_anisotropy;
      bool created = false;
      const ref::SamplerInfo theirs = ref::nxr_sampler(call, &created);
      SamplerLimits limits{true, call.max_sampler_anisotropy};
      const SamplerChoice ours = choose_sampler(call.fetch, binding_of(call), call.lod_bias, call.point,
                                                call.anisotropic_override, limits);
      auto [it, added] = made.try_emplace(ours.key, ours.parameters);
      expect(added == created, "a new key exactly where NativeXRenderer makes a new sampler");
      const bool ok = same(sampler_create_info(it->second), theirs, true, what);
      expect(ok, "the sampler kept for a key");
      if (!ok) report(call, what, "kept");
      ++counts.kept;
      counts.shared += !added;
    }
  }
}

void test_gpu(Random& r, uint32_t rounds, int32_t index, Counts& counts) {
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf samplers test";
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    ++g_failures;
    return;
  }
  backend::Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    ++g_failures;
    return;
  }
  std::printf("device: %s, samplerAnisotropy %s, maxSamplerAnisotropy %g\n", device.properties.deviceName,
              device.features.sampler_anisotropy ? "on" : "off",
              double(device.properties.limits.maxSamplerAnisotropy));
  std::string what;
  const int32_t overrides[] = {-1, 4, 0};
  for (int32_t forced : overrides) {
    Samplers samplers;
    expect(samplers.create(device, &error), "samplers");
    samplers.anisotropic_override = forced;
    ref::reset_samplers();
    std::unordered_map<uint64_t, VkSampler> handles;
    std::vector<ref::SamplerCall> pool(64);
    for (auto& c : pool) random_call(r, c, true);
    const uint32_t calls = std::max<uint32_t>(rounds, 1000);
    for (uint32_t i = 0; i < calls; ++i) {
      ref::SamplerCall call = pool[r.below(64)];
      if (r.chance(20)) random_call(r, call, true);
      call.anisotropic_override = forced;
      call.max_sampler_anisotropy = device.properties.limits.maxSamplerAnisotropy;
      const VkSampler sampler = samplers.get(call.fetch, binding_of(call), call.lod_bias, call.point);
      const SamplerChoice ours = choose_sampler(call.fetch, binding_of(call), call.lod_bias, call.point, forced,
                                                samplers.limits());
      expect(sampler != VK_NULL_HANDLE, "the sampler is made");
      auto [it, added] = handles.try_emplace(ours.key, sampler);
      expect(it->second == sampler, "one sampler for each key");
      const SamplerParameters* p = samplers.parameters(ours.key);
      expect(p != nullptr, "the key is kept");
      const ref::SamplerInfo theirs = ref::nxr_sampler(call, nullptr);
      const bool ok = p && same(sampler_create_info(*p), theirs, device.features.sampler_anisotropy, what);
      expect(ok, "the sampler made is NativeXRenderer's");
      if (!ok) report(call, what, "gpu");
      ++counts.gpu;
    }
    expect(samplers.count() == handles.size(), "as many samplers as keys");
    expect(samplers.failures() == 0, "no vkCreateSampler failed");
    counts.gpu_samplers += samplers.count();
    samplers.destroy();
  }
  device.destroy();
  instance.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1;
  uint32_t rounds = 100000;
  bool gpu = true;
  int32_t index = -1;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::strtoul(argv[++i], nullptr, 10));
    else if (!std::strcmp(argv[i], "--no-gpu")) gpu = false;
    else if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
  }
  Random r(seed);
  Counts counts;
  test_cpu(r, rounds, counts);
  if (gpu) test_gpu(r, rounds / 10, index, counts);
  std::printf("test_samplers seed %llu: %llu alone (%llu without the feature), %llu kept (%llu shared a sampler), "
              "%llu anisotropic, %llu point, %llu base map, %llu border, %llu forced; gpu %llu calls, %llu samplers; "
              "%llu checks, %d failures\n",
              (unsigned long long)seed, (unsigned long long)counts.alone, (unsigned long long)counts.no_feature,
              (unsigned long long)counts.kept, (unsigned long long)counts.shared, (unsigned long long)counts.aniso,
              (unsigned long long)counts.point, (unsigned long long)counts.base_map,
              (unsigned long long)counts.border, (unsigned long long)counts.forced, (unsigned long long)counts.gpu,
              (unsigned long long)counts.gpu_samplers, (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
