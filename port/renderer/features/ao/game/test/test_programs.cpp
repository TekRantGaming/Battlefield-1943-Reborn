// Our own form of the effects' programs against NativeXRenderer's, on the GPU and with no window.
//
// Some passes of the occlusion and the light read their pictures in an order of ours: every read of a pass first, then
// the reckoning, with the loops' ends known to the compiler (../../shaders/*_first.glsl). The numbers must be the same.
// Here both forms of a pass work on the same random pictures with the constants our own apply() gives it, and every
// word either writes is compared. Two numbers that are none (NaN) count as the same.
//
// The pictures are no scenes: planes, steps and noise, sky in between, now and then an infinity or no number at all,
// and sizes from 16 to 300 pixels a side, so the picture's edge and the padding behind it take part in every round.
//
//   test_programs --spirv <folder with ours/ and nxr/> --pairs <name=name,...> [--seed N] [--rounds N] [--device N]
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "../../src/gtao.h"
#include "../../src/ssgi.h"

using namespace bf::render;
using namespace bf::render::features;
using namespace bf::render::features::ao;

namespace {

uint64_t g_checks = 0;
int g_failures = 0;

bool expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok && ++g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
  return ok;
}

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull ^ 0xD1B54A32D192ED03ull) { next(); }
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return uint32_t((next() >> 32) * n >> 32); }
  float real(float lo, float hi) { return lo + (hi - lo) * float(next() >> 40) / float(1 << 24); }
};

// What a picture holds.
enum class Holds : uint8_t { kColor, kStored, kView, kNormals, kLight, kTerm, kShade, kEdges };

struct Read {
  Holds holds;
  Slot slot = Slot::kPoint;
  uint32_t mips = 1;
  bool whole = false;  // of the target's size, not of the working size
};
struct Write {
  VkFormat format;
  uint32_t mips = 1;
  bool whole = false;
  VkFormat ours = VK_FORMAT_UNDEFINED;  // our form's, when it is a smaller one
  VkFormat of(int form) const { return form && ours ? ours : format; }
};
// Groups of 8 x 8, of 16 x 16, of 16 x 8, and of 8 x 8 over the target.
enum class Over : uint8_t { kEights, kSixteens, kPairs, kTarget };

struct Pass {
  const char* theirs;
  bool light;
  std::vector<Read> reads;
  std::vector<Write> writes;
  Over over;
};

const std::vector<Pass>& passes() {
  constexpr VkFormat kFloat = VK_FORMAT_R32_SFLOAT, kUint = VK_FORMAT_R32_UINT, kHalf4 = VK_FORMAT_R16G16B16A16_SFLOAT;
  using H = Holds;
  using S = Slot;
  static const std::vector<Write> kMain = {{kUint, 1, false, VK_FORMAT_R8_UINT}, {kFloat, 1, false, VK_FORMAT_R8_UNORM}};
  static const std::vector<Pass> all = {
      {"kSsgiRadiance", true, {{H::kColor, S::kPoint, 1, true}, {H::kStored, S::kPoint, 1, true}},
       {{kHalf4}, {kHalf4, 2}, {kHalf4, 3}, {kHalf4, 4}, {kHalf4, 5}}, Over::kSixteens},
      {"kSsgiGather", true, {{H::kView, S::kPoint, 5}, {H::kNormals}, {H::kLight, S::kLinear, 5}, {H::kStored}},
       {{kHalf4}}, Over::kEights},
      {"kSsgiTemporal", true, {{H::kLight}, {H::kLight}, {H::kView}, {H::kStored}}, {{kHalf4}}, Over::kEights},
      {"kSsgiDenoise", true, {{H::kLight}, {H::kView}, {H::kNormals}, {H::kStored}}, {{kHalf4}}, Over::kEights},
      {"kGtaoSmoothH", false, {{H::kNormals}, {H::kView}}, {{kUint}}, Over::kEights},
      {"kGtaoSmoothV", false, {{H::kNormals}, {H::kView}}, {{kUint}}, Over::kEights},
      {"kGtaoMainLow", false, {{H::kView, S::kPoint, 5}, {H::kNormals}}, kMain, Over::kEights},
      {"kGtaoMainMedium", false, {{H::kView, S::kPoint, 5}, {H::kNormals}}, kMain, Over::kEights},
      {"kGtaoMainHigh", false, {{H::kView, S::kPoint, 5}, {H::kNormals}}, kMain, Over::kEights},
      {"kGtaoDenoise", false, {{H::kTerm}, {H::kEdges}}, {{kUint, 1, false, VK_FORMAT_R8_UINT}}, Over::kPairs},
      {"kGtaoDenoiseLast", false, {{H::kTerm}, {H::kEdges}}, {{kUint, 1, false, VK_FORMAT_R16_UINT}}, Over::kPairs},
      {"kGtaoOutput", false, {{H::kTerm}, {H::kStored, S::kPoint, 1, true}, {H::kView}},
       {{kFloat, 1, true, VK_FORMAT_R16_UNORM}},
       Over::kTarget},
      {"kGtaoTemporal", false,
       {{H::kShade, S::kPoint, 1, true}, {H::kStored, S::kPoint, 1, true}, {H::kShade, S::kPoint, 1, true},
        {H::kStored, S::kPoint, 1, true}},
       {{kFloat, 1, true}, {kFloat, 1, true}}, Over::kTarget},
  };
  return all;
}

VkFormat format_of(Holds holds) {
  switch (holds) {
    case Holds::kColor: case Holds::kLight: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Holds::kNormals: case Holds::kTerm: return VK_FORMAT_R32_UINT;
    default: return VK_FORMAT_R32_SFLOAT;
  }
}
uint32_t texel_bytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 8;
    case VK_FORMAT_R8_UINT: case VK_FORMAT_R8_UNORM: return 1;
    case VK_FORMAT_R16_UINT: case VK_FORMAT_R16_UNORM: return 2;
    default: return 4;
  }
}

uint32_t bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}
uint16_t half(float f) {  // enough for a test: no denormals
  const uint32_t u = bits(f), sign = u >> 16 & 0x8000;
  if ((u & 0x7FFFFFFF) > 0x7F800000) return uint16_t(sign | 0x7E00);
  const int32_t e = int32_t(u >> 23 & 0xFF) - 112;
  return uint16_t(e <= 0 ? sign : e >= 31 ? sign | 0x7C00 : sign | uint32_t(e) << 10 | (u >> 13 & 0x3FF));
}

// A picture of planes, steps and noise. `near_plane` .. `far`: the view depths it takes.
void fill(Rng& r, Holds holds, uint32_t width, uint32_t height, const float* depth_range, std::vector<uint8_t>& out) {
  const uint32_t texel = texel_bytes(format_of(holds));
  const size_t start = out.size();
  out.resize(start + size_t(width) * height * texel);
  const uint32_t block = 2 + r.below(24);
  struct Plane {
    float at, x, y, rough;
    uint32_t kind;
    float color[3];
    uint32_t normal;
  };
  std::vector<Plane> planes(64);
  for (Plane& p : planes) {
    p.at = std::exp(r.real(std::log(0.3f), std::log(400.0f)));
    p.x = r.real(-0.02f, 0.02f) * p.at, p.y = r.real(-0.02f, 0.02f) * p.at;
    p.rough = r.below(3) ? 0.0f : r.real(0.0f, 0.1f) * p.at;
    p.kind = r.below(16);
    for (float& c : p.color) c = r.real(0.0f, 1.0f) * (r.below(8) ? 1.0f : 20.0f);
    p.normal = uint32_t(r.next());
  }
  for (uint32_t y = 0; y < height; ++y) {
    for (uint32_t x = 0; x < width; ++x) {
      const Plane& p = planes[(x / block * 7 + y / block * 13) % planes.size()];
      const float flat = p.at + p.x * float(x % block) + p.y * float(y % block);
      const float view = std::max(flat + p.rough * r.real(-1, 1), 0.01f);
      const uint32_t odd = r.below(4096);
      uint8_t* const to = &out[start + (size_t(y) * width + x) * texel];
      auto one = [&](float f) { std::memcpy(to, &f, 4); };
      switch (holds) {
        case Holds::kView: one(p.kind == 0 ? 1e6f : odd == 0 ? INFINITY : view); break;
        case Holds::kStored: {
          // Stored = near / view within the range; the sky is the far end or past it.
          const float t = p.kind == 0 ? (odd % 3 ? 1.0f : 1.0f - 1e-7f)
                                      : 1.0f - depth_range[2] / std::max(view, depth_range[2]);
          one(depth_range[0] * t + depth_range[1]);
          break;
        }
        case Holds::kNormals: {
          const uint32_t n = r.below(8) ? p.normal + r.below(4) : uint32_t(r.next());
          std::memcpy(to, &n, 4);
          break;
        }
        case Holds::kTerm: {
          const uint32_t n = r.below(256);
          std::memcpy(to, &n, 4);
          break;
        }
        case Holds::kShade: one(r.below(4) ? p.color[0] / 20.0f : r.real(0.0f, 1.0f)); break;
        case Holds::kEdges: one(float(r.below(256)) / 255.0f); break;
        case Holds::kColor: case Holds::kLight: {
          uint16_t c[4];
          for (int i = 0; i < 4; ++i) c[i] = half(i < 3 ? p.color[i] * r.real(0.8f, 1.2f) : r.real(0.0f, 1.0f));
          if (odd == 1) c[r.below(4)] = 0x7C00;
          if (odd == 2) c[r.below(4)] = 0x7E00;
          if (odd == 3) c[r.below(4)] = half(-r.real(0.0f, 40.0f));
          std::memcpy(to, c, 8);
          break;
        }
      }
    }
  }
}

// `b` in a smaller format: the number that it holds against theirs. A step of 8 bits holds an edge exactly, one of 16
// bits holds an occlusion to one step (the card may round either way).
bool same_number(VkFormat theirs, VkFormat ours, const uint8_t* a, const uint8_t* b) {
  uint32_t n = 0;
  std::memcpy(&n, b, texel_bytes(ours));
  if (theirs == VK_FORMAT_R32_UINT) return !std::memcmp(a, &n, 4);
  float f;
  std::memcpy(&f, a, 4);
  const double most = ours == VK_FORMAT_R8_UNORM ? 255.0 : 65535.0, off = double(f) * most - double(n);
  return std::abs(off) <= (ours == VK_FORMAT_R8_UNORM ? 0.001 : 1.0) || (f != f && !n);
}

bool same_texel(VkFormat format, const uint8_t* a, const uint8_t* b) {
  if (!std::memcmp(a, b, texel_bytes(format))) return true;
  if (format == VK_FORMAT_R32_UINT) return false;
  if (format == VK_FORMAT_R32_SFLOAT) {
    uint32_t x, y;
    std::memcpy(&x, a, 4), std::memcpy(&y, b, 4);
    return (x & 0x7FFFFFFF) > 0x7F800000 && (y & 0x7FFFFFFF) > 0x7F800000;
  }
  uint16_t x[4], y[4];
  std::memcpy(x, a, 8), std::memcpy(y, b, 8);
  for (int i = 0; i < 4; ++i) {
    if (x[i] != y[i] && ((x[i] & 0x7FFF) <= 0x7C00 || (y[i] & 0x7FFF) <= 0x7C00)) return false;
  }
  return true;
}

std::vector<uint32_t> read_words(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<uint32_t> words(bytes.size() / 4);
  std::memcpy(words.data(), bytes.data(), words.size() * 4);
  return words;
}

struct Card {
  backend::Instance instance;
  backend::Device device;
  backend::CommandPool pool;
  backend::Allocator allocator;
  Work work;
  bool create(int32_t index, std::string* error) {
    backend::InstanceConfig ic;
    ic.surfaces = false;
    ic.validation = true;  // when the PC has the layer
    if (!instance.create(ic, error)) return false;
    backend::DeviceConfig dc;
    dc.index = index;
    if (!device.create(instance, dc, error)) return false;
    return pool.create(device, device.graphics) && allocator.create(device) &&
           work.create(device, sizeof(Ssgi::Constants), 8, error);
  }
  void destroy() {
    work.destroy();
    pool.destroy();
    allocator.destroy();
    device.destroy();
    instance.destroy();
  }
};

// Every level of an image, one after the other, into or out of a buffer.
std::vector<VkBufferImageCopy> levels(const Texture& t, uint32_t texel, VkDeviceSize at) {
  std::vector<VkBufferImageCopy> out;
  for (uint32_t m = 0; m < t.mips.size(); ++m) {
    VkBufferImageCopy c{};
    c.bufferOffset = at;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1};
    c.imageExtent = {std::max(t.width >> m, 1u), std::max(t.height >> m, 1u), 1};
    at += VkDeviceSize(c.imageExtent.width) * c.imageExtent.height * texel;
    out.push_back(c);
  }
  return out;
}

struct Pair {
  const Pass* pass = nullptr;
  std::string ours;
  Program program[2];
  uint32_t step = 0, quality = 0;  // the constants our program is made for; 0: any
  // The occlusion itself: ours reckons in another order, so a level of 255 now and then is one off, and a sample whose
  // place or mip lies on the border of two falls to the other one.
  // The shared blur of the light adds in another order: the last bit of a half now and then.
  bool nearly() const { return !std::strncmp(pass->theirs, "kGtaoMain", 9) || halves(); }
  bool halves() const { return ours == "kSsgiDenoise5"; }
  uint64_t one_off = 0, more_off = 0, compared = 0;
};

// The working size and the constants of a round.
struct Scene {
  uint32_t width = 0, height = 0, pw = 0, ph = 0;
  float range[3] = {};  // the stored depth's spread and start, the near plane
  Ssgi::Constants light{};
  Gtao::Constants shade{};
};

Scene scene(Rng& r, const Pair& pair) {
  Scene out;
  out.width = 16 + r.below(285), out.height = 16 + r.below(285);
  Projection p;
  p.px = r.real(0.8f, 2.0f), p.py = p.px * r.real(1.0f, 2.0f);
  p.cx = r.below(2) ? 0.0f : r.real(-0.1f, 0.1f), p.cy = r.below(2) ? 0.0f : r.real(-0.1f, 0.1f);
  const float near_plane = r.real(0.05f, 0.5f), far_plane = r.real(500.0f, 5000.0f);
  p.a = far_plane / (far_plane - near_plane), p.b = -near_plane * p.a;
  const bool reversed = r.below(2);
  const float z_min = reversed ? 1.0f : 0.0f, z_max = reversed ? 0.0f : 1.0f;
  out.range[0] = z_max - z_min, out.range[1] = z_min, out.range[2] = near_plane;
  const Mat4d last = {1, r.real(-0.01f, 0.01f), 0, r.real(-0.05f, 0.05f), r.real(-0.01f, 0.01f), 1, 0,
                      r.real(-0.05f, 0.05f), 0, 0, 1, 0, 0, 0, 0, 1};
  const uint64_t frame = 100 + r.below(64);
  const bool half = pair.step ? pair.step == 2 : r.below(2) != 0, history = r.below(8) != 0;
  if (pair.pass->light) {
    SsgiSettings s;
    s.mode = 1;
    s.quality = pair.quality ? int(pair.quality) : 1 + int(r.below(3));
    s.resolution = half ? SsgiSettings::Resolution::kHalf : SsgiSettings::Resolution::kFull;
    s.distance = 1 + int(r.below(4));
    s.sunlit = r.below(2) ? s.sunlit : r.real(0.0f, 2.0f);
    Ssgi ssgi;
    ssgi.configure(s);
    Ssgi::Inputs in;
    in.width = out.width, in.height = out.height, in.projection = p, in.z_min = z_min, in.z_max = z_max;
    in.frame = frame - 1, in.reprojection = &last, in.votes = in.offers = 8;
    in.ao_on = r.below(2);
    bool is_half, local, had;
    ssgi.constants_for(in, is_half, local, had, out.pw, out.ph);
    if (history) ssgi.keep_history(frame - 1, p);
    in.frame = frame;
    out.light = ssgi.constants_for(in, is_half, local, had, out.pw, out.ph);
    out.light.mode[3] = float(1u << r.below(pair.halves() ? 2 : 3));  // the blur's step
  } else {
    GtaoSettings s;
    s.mode = 1;
    s.strength = 1 + int(r.below(3));
    s.samples = 1 + int(r.below(3));
    s.quality = half ? GtaoSettings::Quality::kHalf : GtaoSettings::Quality::kFull;
    s.normal_smoothing = 1 + int(r.below(2));
    s.fade = r.below(2) ? 0.0f : r.real(50.0f, 5000.0f);
    Gtao gtao;
    gtao.configure(s);
    Gtao::Inputs in;
    in.width = out.width, in.height = out.height, in.projection = p, in.z_min = z_min, in.z_max = z_max;
    in.frame = frame - 1, in.reprojection = &last, in.votes = in.offers = 8;
    bool is_half, temporal, had;
    gtao.constants_for(in, is_half, temporal, had, out.pw, out.ph);
    if (history) gtao.keep_history(frame - 1, p);
    in.frame = frame;
    out.shade = gtao.constants_for(in, is_half, temporal, had, out.pw, out.ph);
  }
  return out;
}

void round(Card& card, Rng& r, Pair& pair, uint64_t& texels, uint64_t& written) {
  const Pass& pass = *pair.pass;
  const Scene s = scene(r, pair);
  Work& work = card.work;
  const auto& fn = card.device.fn;
  VkCommandBuffer cmd = card.pool.begin();
  if (!expect(work.begin(cmd), "the round's work")) return;
  std::vector<Texture> in(pass.reads.size()), out(pass.writes.size() * 2);
  std::vector<uint8_t> bytes;
  std::vector<std::vector<VkBufferImageCopy>> copies;
  bool made = true;
  for (size_t i = 0; i < in.size(); ++i) {
    const Read& read = pass.reads[i];
    const uint32_t w = read.whole ? s.width : s.pw, h = read.whole ? s.height : s.ph;
    made = made && work.make(cmd, in[i], format_of(read.holds), w, h, read.mips, "a picture to read");
    if (!made) break;
    bytes.resize((bytes.size() + 15) / 16 * 16);
    copies.push_back(levels(in[i], texel_bytes(format_of(read.holds)), bytes.size()));
    for (uint32_t m = 0; m < read.mips; ++m) {
      fill(r, read.holds, std::max(w >> m, 1u), std::max(h >> m, 1u), s.range, bytes);
    }
  }
  for (size_t i = 0; i < out.size(); ++i) {
    const Write& write = pass.writes[i % pass.writes.size()];
    const uint32_t level = write.mips - 1;  // an image of one level, as large as the level that is written
    const uint32_t w = (write.whole ? s.width : s.pw) >> level, h = (write.whole ? s.height : s.ph) >> level;
    made = made && work.make(cmd, out[i], write.of(i >= pass.writes.size()), std::max(w, 1u), std::max(h, 1u), 1, "a picture to write");
  }
  backend::Buffer up, back;
  std::vector<std::vector<VkBufferImageCopy>> reads_back;
  VkDeviceSize total = 0;
  for (size_t i = 0; made && i < out.size(); ++i) {
    const VkFormat format = pass.writes[i % pass.writes.size()].of(i >= pass.writes.size());
    reads_back.push_back(levels(out[i], texel_bytes(format), total));
    total += VkDeviceSize(out[i].width) * out[i].height * texel_bytes(format);
    total = (total + 15) / 16 * 16;
  }
  using backend::MemoryUse;
  made = made && card.allocator.make_buffer(bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUse::kUpload, up) &&
         card.allocator.make_buffer(total, VK_BUFFER_USAGE_TRANSFER_DST_BIT, MemoryUse::kReadback, back);
  if (!expect(made, "the round's pictures")) {
    card.pool.submit(cmd);
    return;
  }
  std::memcpy(up.data(), bytes.data(), bytes.size());
  card.allocator.flush(up.memory);
  for (size_t i = 0; i < in.size(); ++i) {
    fn.vkCmdCopyBufferToImage(cmd, up.handle, in[i].image.handle, VK_IMAGE_LAYOUT_GENERAL, uint32_t(copies[i].size()),
                              copies[i].data());
  }
  // What a pass leaves alone must be the same too: both begin with the same words.
  const VkClearColorValue before{};
  const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  for (const Texture& t : out) {
    fn.vkCmdClearColorImage(cmd, t.image.handle, VK_IMAGE_LAYOUT_GENERAL, &before, 1, &whole);
  }
  work.after_transfer(cmd);
  const std::pair<const void*, uint32_t> block =
      pass.light ? std::pair<const void*, uint32_t>(&s.light, uint32_t(sizeof(s.light)))
                 : std::pair<const void*, uint32_t>(&s.shade, uint32_t(sizeof(s.shade)));
  expect(work.write_constants({block}), "the constants");
  for (int form = 0; form < 2; ++form) {
    uint32_t gx = pass.over == Over::kTarget ? (s.width + 7) / 8 : s.pw / (pass.over == Over::kEights ? 8 : 16);
    uint32_t gy = pass.over == Over::kTarget ? (s.height + 7) / 8 : s.ph / (pass.over == Over::kSixteens ? 16 : 8);
    if (form && pair.ours == "kGtaoSmoothHRow") gx = (s.pw + 63) / 64, gy = s.ph;
    if (form && pair.ours == "kGtaoSmoothVRow") gx = s.pw, gy = (s.ph + 63) / 64;
    if (form && pair.ours == "kSsgiDenoise5") gx = s.pw / 16, gy = s.ph / 16;
    std::vector<View> v;
    for (size_t i = 0; i < in.size(); ++i) v.push_back(in[i].general());
    for (size_t i = 0; i < pass.writes.size(); ++i) v.push_back(out[size_t(form) * pass.writes.size() + i].level(0));
    v.resize(8);
    // Work::dispatch takes a list in braces.
    const size_t n = pass.reads.size() + pass.writes.size();
    bool ok = false;
    if (n == 3) ok = work.dispatch(cmd, pair.program[form], 0, {v[0], v[1], v[2]}, gx, gy);
    if (n == 4) ok = work.dispatch(cmd, pair.program[form], 0, {v[0], v[1], v[2], v[3]}, gx, gy);
    if (n == 5) ok = work.dispatch(cmd, pair.program[form], 0, {v[0], v[1], v[2], v[3], v[4]}, gx, gy);
    if (n == 6) ok = work.dispatch(cmd, pair.program[form], 0, {v[0], v[1], v[2], v[3], v[4], v[5]}, gx, gy);
    if (n == 7) ok = work.dispatch(cmd, pair.program[form], 0, {v[0], v[1], v[2], v[3], v[4], v[5], v[6]}, gx, gy);
    expect(ok, pair.ours + ": a dispatch");
  }
  for (size_t i = 0; i < out.size(); ++i) {
    fn.vkCmdCopyImageToBuffer(cmd, out[i].image.handle, VK_IMAGE_LAYOUT_GENERAL, back.handle,
                              uint32_t(reads_back[i].size()), reads_back[i].data());
  }
  VkMemoryBarrier seen{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  seen.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  seen.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &seen, 0, nullptr, 0,
                          nullptr);
  const uint64_t point = card.pool.submit(cmd);
  expect(point && card.device.graphics.wait(point), "the round's submit");
  card.allocator.invalidate(back.memory);
  for (size_t i = 0; i < pass.writes.size(); ++i) {
    const VkFormat format = pass.writes[i].format, small_one = pass.writes[i].of(1);
    const uint32_t texel = texel_bytes(format), our_texel = texel_bytes(small_one), w = out[i].width, h = out[i].height;
    const uint8_t* a = back.data() + reads_back[i][0].bufferOffset;
    const uint8_t* b = back.data() + reads_back[pass.writes.size() + i][0].bufferOffset;
    uint64_t wrong = 0, first = 0;
    for (uint64_t t = 0; t < uint64_t(w) * h; ++t) {
      const bool same = small_one == format ? same_texel(format, a + t * texel, b + t * texel)
                                            : same_number(format, small_one, a + t * texel, b + t * our_texel);
      if (!i && pair.nearly()) {
        bool one = false;
        if (pair.halves()) {
          uint16_t x[4], y[4];
          std::memcpy(x, a + t * texel, 8), std::memcpy(y, b + t * texel, 8);
          one = true;
          for (int k = 0; k < 4; ++k) one = one && std::abs(int(x[k]) - int(y[k])) <= 1;
        } else {
          uint32_t x = 0, y = 0;
          std::memcpy(&x, a + t * texel, 4), std::memcpy(&y, b + t * our_texel, our_texel);
          one = std::max(x, y) - std::min(x, y) == 1;
        }
        ++pair.compared;
        if (!same) ++(one ? pair.one_off : pair.more_off);
      } else if (!same && !wrong++) {
        first = t;
      }
      for (uint32_t k = 0; k < texel; ++k) {
        if (a[t * texel + k]) {
          ++written;
          break;
        }
      }
    }
    texels += uint64_t(w) * h;
    if (!expect(!wrong, pair.ours + ": picture " + std::to_string(i) + " has " + std::to_string(wrong) + " of " +
                            std::to_string(uint64_t(w) * h) + " other texels, the first at " +
                            std::to_string(first % w) + "," + std::to_string(first / w) + " of " + std::to_string(w) +
                            " x " + std::to_string(h)) &&
        g_failures <= 5) {
      uint32_t x[2] = {}, y[2] = {};
      std::memcpy(x, a + first * texel, texel), std::memcpy(y, b + first * our_texel, our_texel);
      std::printf("     theirs %08X %08X, ours %08X %08X\n", x[0], x[1], y[0], y[1]);
    }
  }
  for (Texture& t : in) work.retire(t);
  for (Texture& t : out) work.retire(t);
  card.allocator.destroy(up);
  card.allocator.destroy(back);
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1;
  uint32_t rounds = 60;
  int32_t index = -1;
  std::string folder, names;
  for (int i = 1; i + 1 < argc; ++i) {
    if (!std::strcmp(argv[i], "--spirv")) folder = argv[++i];
    else if (!std::strcmp(argv[i], "--pairs")) names = argv[++i];
    else if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[++i], nullptr, 10);
    else if (!std::strcmp(argv[i], "--rounds")) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--device")) index = std::atoi(argv[++i]);
  }
  Card card;
  std::string error;
  if (!card.create(index, &error)) {
    std::printf("test_programs: %s\n", error.c_str());
    return 1;
  }
  // theirs=ours[:step[:quality]], with commas between.
  for (size_t at = 0; at < names.size();) {
    size_t end = names.find(',', at);
    if (end == std::string::npos) end = names.size();
    std::string one = names.substr(at, end - at);
    at = end + 1;
    const size_t eq = one.find('=');
    const std::string theirs = one.substr(0, eq);
    std::string ours = eq == std::string::npos ? theirs : one.substr(eq + 1);
    Pair pair;
    if (const size_t colon = ours.find(':'); colon != std::string::npos) {
      pair.step = uint32_t(std::atoi(ours.c_str() + colon + 1));
      if (const size_t more = ours.find(':', colon + 1); more != std::string::npos) {
        pair.quality = uint32_t(std::atoi(ours.c_str() + more + 1));
      }
      ours.resize(colon);
    }
    pair.ours = ours;
    for (const Pass& p : passes()) {
      if (theirs == p.theirs) pair.pass = &p;
    }
    if (!expect(pair.pass != nullptr, theirs + ": no such pass")) continue;
    const std::vector<uint32_t> words[2] = {read_words(folder + "/nxr/" + theirs + ".spv"),
                                            read_words(folder + "/ours/" + ours + ".spv")};
    if (!expect(!words[0].empty() && !words[1].empty(), ours + ": the words of both")) continue;
    bool made = true;
    for (int form = 0; form < 2; ++form) {
      const Code code{words[form].data(), words[form].size() * 4};
      std::vector<Slot> s;
      for (const Read& read : pair.pass->reads) s.push_back(read.slot);
      for (size_t i = 0; i < pair.pass->writes.size(); ++i) s.push_back(Slot::kImage);
      const size_t n = s.size();
      s.resize(8);
      Program& p = pair.program[form];
      if (n == 3) made = made && p.compute(card.work, code, {s[0], s[1], s[2]}, ours.c_str());
      if (n == 4) made = made && p.compute(card.work, code, {s[0], s[1], s[2], s[3]}, ours.c_str());
      if (n == 5) made = made && p.compute(card.work, code, {s[0], s[1], s[2], s[3], s[4]}, ours.c_str());
      if (n == 6) made = made && p.compute(card.work, code, {s[0], s[1], s[2], s[3], s[4], s[5]}, ours.c_str());
      if (n == 7) made = made && p.compute(card.work, code, {s[0], s[1], s[2], s[3], s[4], s[5], s[6]}, ours.c_str());
    }
    if (expect(made, ours + ": the programs")) {
      Rng r(seed);
      uint64_t texels = 0, written = 0;
      for (uint32_t i = 0; i < rounds; ++i) round(card, r, pair, texels, written);
      std::printf("%-26s against %-16s %u rounds, %llu texels, %.0f%% of them not empty\n", ours.c_str(),
                  theirs.c_str(), rounds, (unsigned long long)texels,
                  100.0 * double(written) / double(std::max<uint64_t>(texels, 1)));
      if (pair.nearly()) {
        const double all = double(std::max<uint64_t>(pair.compared, 1));
        std::printf("  one level of 255 off: %.4f%%, more: %.4f%%\n", 100.0 * double(pair.one_off) / all,
                    100.0 * double(pair.more_off) / all);
        expect(double(pair.one_off) < 0.01 * all && double(pair.more_off) < 0.001 * all, ours + ": the levels");
      }
    }
    card.device.wait_idle();
    for (Program& p : pair.program) p.destroy();
  }
  card.destroy();
  std::printf("programs: seed %llu, %llu checks, %d failures\n", (unsigned long long)seed, (unsigned long long)g_checks,
              g_failures);
  return g_failures ? 1 : 0;
}
