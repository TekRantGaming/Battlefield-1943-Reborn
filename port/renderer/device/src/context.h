// What one call of an entry works with (task T-0040): the state, guest memory and the host it runs in.
#pragma once
#include <bit>
#include <climits>
#include <cmath>
#include <cstdint>

#include "guest.h"
#include "layout.h"
#include "state.h"

namespace bf::device {

// What the native device needs from outside of itself. The runtime of T-0098 or the test glue gives it.
class Host {
 public:
  virtual ~Host() = default;
  // A game or kernel function at its address: the allocator, the thread's id, a part that another task owns.
  // For an address of one of the entries it is the original's body.
  virtual uint64_t call(uint32_t address, const uint32_t* args, uint32_t count) = 0;
  // The state of a device that was just allocated and cleared.
  virtual State& created(uint32_t device) = 0;
  // The original stops the machine, or writes outside of what it owns.
  virtual void fault(uint32_t code) = 0;
  // A resource that leaves a recording device: it gets a fence when the buffer runs. True: the host keeps it for the
  // run. False: it goes into the guest list of the buffer, as in the original.
  virtual bool keeps_resource(uint32_t /*device*/, uint32_t /*resource*/) { return false; }
  // The screen as the game is told of it, at the start of the device that draws for the program.
  struct Screen {
    uint32_t width = 1280, height = 720;
    float refresh = 60.0f;
  };
  virtual Screen screen() { return {}; }
  // The number of the next fence.
  virtual uint32_t next_fence() { return 3; }
  // Waits until everything called so far is drawn: the device's surfaces go away after it.
  virtual void finish() {}
};

enum class Mode {
  kNative,   // no packets and no shadow: the state and the kept guest fields
  kMirror,   // no packets, and the shadow kept: whoever reads the guest device still finds the library's fields
  kBridge,   // also the shadow and the few packets that the library's own draws need (until T-0041)
  kPredict,  // next to the original: the stores go to an overlay and nothing outside is called
};

struct Args {
  uint64_t r[8] = {};  // r3 to r10
  uint32_t w(uint32_t i) const { return uint32_t(r[i]); }
};

namespace game {
// Game and kernel functions that the entries call.
constexpr uint32_t kRecordBlock = 0x82176E98;
constexpr uint32_t kAllocate = 0x82377B80;
constexpr uint32_t kFree = 0x82377CB8;
constexpr uint32_t kThreadId = 0x827D81E0;
constexpr uint32_t kProcessType = 0x829FA7FC;
constexpr uint32_t kRelease = 0x82176440;  // of a resource
constexpr uint32_t kCreateTexture = 0x821723C8;
constexpr uint32_t kCreateSurface = 0x821724E8;
constexpr uint32_t kWindowScissorPackets = 0x821611B0;
constexpr uint32_t kMiscControlPackets = 0x82173F08;
constexpr uint32_t kShaderGprPackets = 0x8217B898;
// Game data. The first is the import of the kernel's variable that names the device that draws for the program.
constexpr uint32_t kMainDeviceImport = 0x820007F0;
constexpr uint32_t kViewportAll = 0x820C32E4;
constexpr uint32_t kScissorAll = 0x820C32FC;
constexpr uint32_t kAnisotropyCodes = 0x820C3310;
constexpr uint32_t kTimeBaseInitial = 0x82AF1910;
constexpr uint32_t kStateTable = 0x82AEF990;
constexpr uint32_t kStateRows = 101;
constexpr uint32_t kSamplerTable = 0x82AEFE50;
constexpr uint32_t kSamplerRows = 20;
}  // namespace game

// Puts the bits of `value` under `mask` into `word`.
constexpr uint32_t insert(uint32_t word, uint32_t value, uint32_t mask) { return (word & ~mask) | (value & mask); }

// The GPU's address of a guest address.
constexpr uint32_t gpu_page_bit(uint32_t a) { return (((a >> 20) & 0xFFF) + 512) & 0x1000; }
constexpr uint32_t gpu_address(uint32_t a) { return gpu_page_bit(a) + (a & 0x1FFFFFFF); }

// The floating point rules of the Level 1 model (docs/verify/nan-model.md): lfs and stfs move a NaN as it is,
// arithmetic gives the first NaN operand quieted, and an invalid operation gives the positive default NaN.
inline double widen(uint32_t bits) {
  if ((bits & 0x7FFFFFFFu) > 0x7F800000u) {
    return std::bit_cast<double>((uint64_t(bits & 0x80000000u) << 32) | 0x7FF0000000000000ull |
                                 (uint64_t(bits & 0x007FFFFFu) << 29));
  }
  return double(std::bit_cast<float>(bits));
}
inline uint32_t narrow(double value) {
  const uint64_t bits = std::bit_cast<uint64_t>(value);
  if ((bits & 0x7FFFFFFFFFFFFFFFull) > 0x7FF0000000000000ull) {
    return uint32_t((bits >> 32) & 0xC0000000u) | uint32_t((bits >> 29) & 0x3FFFFFFFu);
  }
  return std::bit_cast<uint32_t>(float(value));
}
template <class Op>
inline double single_result(double a, double b, Op op) {
  constexpr uint64_t kQuiet = 0x0008000000000000ull, kDefault = 0x7FF8000000000000ull;
  double r;
  if (std::isnan(a)) {
    r = std::bit_cast<double>(std::bit_cast<uint64_t>(a) | kQuiet);
  } else if (std::isnan(b)) {
    r = std::bit_cast<double>(std::bit_cast<uint64_t>(b) | kQuiet);
  } else {
    r = op(a, b);
    if (std::isnan(r)) r = std::bit_cast<double>(kDefault);
  }
  return double(float(r));
}
inline double fmuls(double a, double b) { return single_result(a, b, [](double x, double y) { return x * y; }); }
inline double fadds(double a, double b) { return single_result(a, b, [](double x, double y) { return x + y; }); }
inline double fsubs(double a, double b) { return single_result(a, b, [](double x, double y) { return x - y; }); }

// fctiwz and fctidz of the reference.
inline int32_t truncate32(double v) {
  if (std::isnan(v) || v < double(INT_MIN)) return INT_MIN;
  if (v >= double(INT_MAX)) return INT_MAX;
  return int32_t(v);
}
inline int64_t truncate64(double v) {
  constexpr double kTwo63 = 9223372036854775808.0;
  if (v > kTwo63) return LLONG_MAX;
  if (!(v < kTwo63) || v < -kTwo63) return LLONG_MIN;
  return int64_t(v);
}

struct Context {
  State& state;
  Guest& guest;
  Host& host;
  Mode mode;
  // Set when a prediction cannot go on (it would need the host): its stores are not compared.
  bool unpredicted = false;

  uint32_t device() const { return state.device; }
  // The program has kMirror alone.
  bool mirrors() const { return !kCompared || mode != Mode::kNative; }
  bool calls_out() const { return !kCompared || mode != Mode::kPredict; }

  template <uint32_t O>
  void put(Word<O>& field, uint32_t value) {
    field.value = value;
    if (mirrors()) guest.store32(device() + O, value);
  }
  // An index past the end goes where the XDK's device has it, as in the original.
  template <uint32_t O, uint32_t N>
  void put(Words<O, N>& field, uint32_t index, uint32_t value) {
    if (index < N) field.value[index] = value;
    if (mirrors() || index >= N) guest.store32(device() + O + 4 * index, value);
  }
  template <uint32_t O, uint32_t N>
  void put(Bytes<O, N>& field, uint32_t index, uint8_t value) {
    if (index < N) field.value[index] = value;
    if (mirrors() || index >= N) guest.store8(device() + O + index, value);
  }
  template <uint32_t O, uint32_t N>
  uint32_t get(const Words<O, N>& field, uint32_t index) const {
    return index < N ? field.value[index] : guest.load32(device() + O + 4 * index);
  }
  template <uint32_t O, uint32_t N>
  uint8_t get(const Bytes<O, N>& field, uint32_t index) const {
    return index < N ? field.value[index] : guest.load8(device() + O + index);
  }
  // A bit in a byte of flags that the library's own code still reads.
  void put_flag(uint32_t offset, uint8_t bit, bool on) {
    if (!mirrors()) return;
    const uint8_t byte = guest.load8(device() + offset);
    guest.store8(device() + offset, uint8_t((byte & ~bit) | (on ? bit : 0)));
  }

  // The dirty masks stay in guest memory, since the engine changes them too.
  void mark(uint64_t bits) { guest.or64(device() + at::kStateDirty, bits); }
  void mark_fetch(uint64_t bits) { guest.or64(device() + at::kFetchDirty, bits); }
  void mark_misc(uint64_t bits) { guest.or64(device() + at::kMiscDirty, bits); }

  template <class... A>
  uint64_t call(uint32_t address, A... args) {
    if (!calls_out()) return 0;
    const uint32_t list[] = {uint32_t(args)..., 0u};
    return host.call(address, list, uint32_t(sizeof...(A)));
  }
};

// Shared by the entries and by the calls that the original makes between them.
void release_resource(Context& c, uint32_t resource);
uint32_t add_reference(Context& c, uint32_t resource);
void set_scissor(Context& c, uint32_t left, uint32_t top, uint32_t right, uint32_t bottom);
void set_viewport(Context& c, uint32_t viewport);
void set_texture(Context& c, uint32_t sampler, uint32_t texture, uint64_t mask);
void set_render_target(Context& c, uint32_t index, uint32_t surface);
void set_depth_surface(Context& c, uint32_t surface);
void set_vertex_shader(Context& c, uint32_t shader);
void set_pixel_shader(Context& c, uint32_t shader);
void set_declaration(Context& c, uint32_t declaration);
void set_indices(Context& c, uint32_t buffer);
void set_stream(Context& c, uint32_t stream, uint32_t buffer, uint32_t offset);

}  // namespace bf::device
