// The life of a device: creation, its defaults, the bindings reset, the owner thread (task T-0040). The original
// bodies are src/d3d/c1087 and 0x8217C208.
//
// The original's start also woke the graphics chip: its ring, its interrupt, its picture memory and the display. There
// is no chip here, so a start is the fields that somebody reads, and the surfaces that the game asks for.
#include "lifecycle.h"

#include <atomic>
#include <iterator>

#include "constants.h"
#include "entries.h"

namespace bf::device {
namespace {

constexpr uint32_t kOutOfMemory = 0x8007000Eu;
constexpr uint32_t kDeviceAttributes = 0x24800000u;
constexpr uint32_t kAllocationBytes = 24192;
constexpr uint32_t kTypeCommandBuffer = 2;
constexpr uint32_t kProcessSystem = 2;
constexpr uint32_t kFloat3 = 0x002A23B9u;
constexpr uint32_t kNoSetter = 0x821F8D10;  // the table's setter that returns at once

void run_setter(Context& c, uint32_t setter, uint32_t first, uint32_t second) {
  if (setter == kNoSetter) return;
  Args args;
  args.r[0] = c.device();
  args.r[1] = first;
  args.r[2] = second;
  if (const Entry* entry = find_entry(setter)) {
    entry->run(c, args);
  } else if (c.calls_out()) {
    c.call(setter, c.device(), first, second);
  } else {
    c.unpredicted = true;
  }
}

}  // namespace

void register_defaults(Context& c) {
  Guest& g = c.guest;
  State& s = c.state;
  const uint32_t d = c.device();
  g.store64(d + at::kPendingRange, 0xFFFFFFFFull);
  for (uint32_t i = 0; i < kSamplers; ++i) {
    const uint32_t word = d + at::kFetchConstants + 24 * i;
    g.store32(word, g.load32(word) & ~3u);  // textures
  }
  for (uint32_t i = 0; i < 18; ++i) {
    const uint32_t word = d + at::kFetchConstants + 24 * kSamplers + 8 * i;
    g.store32(word, (g.load32(word) & ~3u) | 1);  // vertex data
  }
  c.put(s.view.screen_scissor, 1, 0x20002000);
  c.put(s.programs.constant_window, 0, 0x000FF000);
  c.put(s.programs.constant_window, 1, 0x000FF100);
  c.put(s.geometry.dealloc, 16);
  c.put(s.raster.clip_control, s.raster.clip_control.value | 0x80000);
  c.put(s.tessellation.reuse_depth, 14);
  c.put(s.geometry.vertex_reuse, 14);
  c.put(s.raster.line_width, 8);
  c.put(s.programs.mode, 4);
  c.put(s.raster.control, s.raster.control.value | 0x10000);
  c.put(s.geometry.maximum_index, 0x00FFFFFF);
  c.put(s.raster.vertex_control, 4);
  c.put(s.fixed.sample_count, 2);
  disown_all(c);
  if (c.mirrors()) g.store32(d + at::kMiscControl, 14);
}

void state_defaults(Context& c) {
  Guest& g = c.guest;
  State& s = c.state;
  const uint32_t d = c.device();
  const uint32_t interval = s.options.present_interval.value;
  const uint32_t creation = s.options.creation.value;
  for (uint32_t i = 0; i < game::kStateRows; ++i) {
    const uint32_t row = game::kStateTable + 12 * i, setter = g.load32(row + 4);
    g.store32(d + at::kStateSetters + 4 * i, setter);
    g.store32(d + at::kStateGetters + 4 * i, g.load32(row));
    run_setter(c, setter, g.load32(row + 8), 0);
  }
  for (uint32_t sampler = 0; sampler < kSamplers; ++sampler) {
    for (uint32_t i = 0; i < game::kSamplerRows; ++i) {
      const uint32_t row = game::kSamplerTable + 12 * i, setter = g.load32(row + 4);
      g.store32(d + at::kSamplerSetters + 4 * i, setter);
      g.store32(d + at::kSamplerGetters + 4 * i, g.load32(row));
      run_setter(c, setter, sampler, g.load32(row + 8));
    }
    set_texture(c, sampler, 0, dirty::from_top(sampler + 32));
  }
  if (c.mode == Mode::kBridge) c.call(game::kMiscControlPackets, d, 2);
  if (c.mode == Mode::kPredict || c.mode == Mode::kMirror) {
    g.store32(d + at::kMiscControl, insert(g.load32(d + at::kMiscControl), 2 << 12, 0x3000));
  }
  // The built in declaration: one element of three floats in stream 0. It is a guest object.
  const uint32_t built_in = d + at::kBuiltInDeclaration;
  g.store32(built_in, 5);
  g.store32(built_in + 4, 1);
  g.store32(built_in + 24, 1);
  g.store32(built_in + 28, 0);
  g.store32(built_in + 48, 0);
  g.store32(built_in + 52, 0);  // stream and offset
  g.store32(built_in + 56, kFloat3);
  g.store8(built_in + 60, 0);
  g.store8(built_in + 61, 0);
  g.store8(built_in + 62, 0);
  g.store32(built_in + 64, 0x00FF0000);
  g.store32(built_in + 68, 0xFFFFFFFFu);
  // The original's low byte comes from an unwritten stack byte (docs/notes/c1087.md). Here it is 0.
  g.store32(built_in + 72, 0);
  g.store32(built_in + 240, 2);
  c.put(s.programs.declaration, built_in);
  c.mark(dirty::kVertexProgram);
  c.put(s.options.present_interval, interval);
  c.put(s.options.creation, insert(s.options.creation.value, creation, 1));

  const uint8_t flags = g.load8(d + at::kFlags0);
  if (c.mirrors()) {
    g.store32(d + at::kPredicatedPackets, 0);
    bool per_tile = false;
    if (!(flags & 8) && !(flags & 4) && !g.load8(d + at::kDrawFlagsIndex)) {
      per_tile = flags & 0x10;
      if (!per_tile && (flags & 0x20)) {
        per_tile = true;
        for (uint32_t i = 0; i < 5; ++i) {
          const uint32_t bound = s.targets.surface.value[i];
          if (bound && g.load32(d + at::kTiledSurfaces + 4 * i) != bound) per_tile = false;
        }
      }
    }
    g.store32(d + at::kBinMask, 0xFFFFFFFFu);
    g.store32(d + at::kBinMask + 4, 0);
    g.store32(d + at::kPredication, 0);
    g.store32(d + at::kPredication + 4, 0);
    c.put_flag(at::kFlags0, 1, per_tile);
  }
  if (c.mode == Mode::kBridge && !(flags & 0x80)) c.call(game::kShaderGprPackets, d, 0, 0, 0);
}

void reset_bindings(Context& c) {
  Guest& g = c.guest;
  State& s = c.state;
  const uint32_t d = c.device();
  for (uint32_t i = 0; i < kRenderTargets; ++i) {
    if (s.targets.surface.value[i] != g.load32(d + at::kOwnBackBuffer)) set_render_target(c, i, 0);
  }
  if (s.targets.surface.value[kDepthSurface] != g.load32(d + at::kOwnDepthSurface)) set_depth_surface(c, 0);
  set_vertex_shader(c, 0);
  set_pixel_shader(c, 0);
  set_declaration(c, 0);
  set_indices(c, 0);
  for (uint32_t i = 0; i < kStreams; ++i) {
    release_resource(c, s.geometry.buffer.value[i]);
    c.put(s.geometry.buffer, i, 0);
    const uint8_t patched = g.load8(d + at::kStreamState + i);
    if (c.mirrors()) g.store8(d + at::kStreamChanged + i, 1);
    if (patched != 1) c.mark(dirty::kVertexProgram);
  }
  for (uint32_t sampler = 0; sampler < kSamplers; ++sampler) {
    set_texture(c, sampler, 0, dirty::from_top(sampler + 32));
  }
}

namespace {

// The format of the front buffer that a given one stands for.
uint32_t front_format(uint32_t format) {
  switch (format) {
    case 0:
    case 0x28280186u: return 0x28280106u;
    case 0x18280186u: return 0x18280106u;
    case 0x282801B6u: return 0x28280136u;
    case 0x182801B6u: return 0x18280136u;
    default: return format;
  }
}

// RtlInitializeCriticalSection: nobody holds it.
void clear_lock(Guest& g, uint32_t lock) {
  g.store8(lock, 1);
  g.store32(lock + 16, 0xFFFFFFFFu);
}

void set_all(Guest& g, uint32_t address, uint32_t words) {
  for (uint32_t i = 0; i < words; ++i) g.store32(address + 4 * i, 0xFFFFFFFFu);
}

// The surfaces that the parameters ask for (8216C008). False when the game has no memory left.
bool make_surfaces(Context& c, uint32_t parameters) {
  Guest& g = c.guest;
  const uint32_t d = c.device();
  const auto word = [&](uint32_t offset) { return g.load32(parameters + offset); };
  const uint32_t width = word(given::kWidth), height = word(given::kHeight), samples = word(given::kSamples);
  const uint32_t format = front_format(word(given::kFrontFormat));
  const Host::Screen screen = c.host.screen();
  g.store32(d + at::kDisplay, screen.width);
  g.store32(d + at::kDisplay + 4, screen.height);
  g.store32(d + at::kDisplay + 8, screen.width);
  g.store32(d + at::kDisplay + 12, uint32_t(screen.refresh + 0.5f));
  if (!word(given::kNoFrontBuffer)) {
    const uint32_t front = uint32_t(c.call(game::kCreateTexture, width, height, 1, 1, 0, format, 0, 3));
    if (!front) return false;
    g.store32(d + at::kOwnFrontBuffer, front);
  }
  if (!word(given::kNoBackBuffer)) {
    const uint32_t back =
        uint32_t(c.call(game::kCreateSurface, width, height, word(given::kBackFormat), samples, 0));
    if (!back) return false;
    g.store32(d + at::kOwnBackBuffer, back);
    set_render_target(c, 0, back);
  }
  if (word(given::kMakeDepth)) {
    const uint32_t depth =
        uint32_t(c.call(game::kCreateSurface, width, height, word(given::kDepthFormat), samples, 0));
    if (!depth) return false;
    g.store32(d + at::kOwnDepthSurface, depth);
    set_depth_surface(c, depth);
  }
  uint8_t bytes[given::kBytes];
  g.read(parameters, bytes, sizeof(bytes));
  g.write(d + at::kParameters, bytes, sizeof(bytes));
  c.put(c.state.options.present_interval, g.load32(d + c.state.options.present_interval.kOffset));
  if ((format & 0x3FFC0000u) != 0x24900000u) {
    g.store32(d + at::kParameters + given::kFrontFormat, (format & 63) | 0x28280100u);
  }
  return true;
}

// The device that draws for the program (8216C468).
bool start_main_device(Context& c, uint32_t parameters) {
  Guest& g = c.guest;
  const uint32_t d = c.device();
  clear_lock(g, d + at::kLocks);
  clear_lock(g, d + at::kLocks + 28);
  g.store8(d + at::kFlags2, g.load8(d + at::kFlags2) | 4);
  g.store32(g.load32(game::kMainDeviceImport), d);
  g.store32(d + at::kFence, c.host.next_fence());
  register_defaults(c);
  if (!make_surfaces(c, parameters)) return false;
  state_defaults(c);
  set_all(g, d + at::kVertexConstantsDirty, 10);  // everything is to be sent
  for (const uint32_t field : at::kNoneYet) g.store32(d + field, 0xFFFFFFFFu);
  set_all(g, d + at::kCaptureMarks, at::kCaptureMarkCount);
  return true;
}

// A device that only records command buffers.
void start_recording_device(Context& c) {
  Guest& g = c.guest;
  const uint32_t d = c.device();
  g.store8(d + at::kFlags0, g.load8(d + at::kFlags0) | 0x80);
  for (const uint32_t field : at::kRecordNoneYet) g.store32(d + field, 0xFFFFFFFFu);
  register_defaults(c);
  state_defaults(c);
  set_all(g, d + at::kVertexConstantsDirty, 10);
}

}  // namespace

uint32_t create_device(Context& c, const Args& a) {
  Guest& g = c.guest;
  const uint32_t type = a.w(1), behavior = a.w(3), parameters = a.w(4), out = a.w(5);
  g.store32(out, 0);
  const uint32_t memory = uint32_t(c.call(game::kAllocate, kAllocationBytes, kDeviceAttributes));
  if (!memory) return kOutOfMemory;
  const uint32_t d = (memory + 131) & ~127u;
  g.store32(d - 4, memory);
  static constexpr uint8_t kZero[at::kDeviceBytes] = {};
  g.write(d, kZero, sizeof(kZero));
  Context made{c.host.created(d), g, c.host, c.mode};
  g.store32(d + at::kReferences, 1);
  g.store64(d + at::kTimeBase, g.load64(game::kTimeBaseInitial));
  g.store32(d + at::kOwnerThread, uint32_t(c.call(game::kThreadId)));
  g.store32(d + at::kSystemProcess, uint32_t(c.call(game::kProcessType)) == kProcessSystem ? 1 : 0);
  if (type == kTypeCommandBuffer) {
    start_recording_device(made);
  } else {
    uint32_t flags = behavior;
    if (!(flags & 0x100) && !(flags & 0x3F000000u)) flags |= 0x0C000000u;
    made.put(made.state.options.creation, flags);
    if (!start_main_device(made, parameters)) {
      release_device(made);
      return kOutOfMemory;
    }
  }
  g.store32(out, d);
  return 0;
}

uint32_t release_device(Context& c) {
  Guest& g = c.guest;
  const uint32_t d = c.device();
  const uint32_t references = g.load32(d + at::kReferences);
  if (references != 1) {
    g.store32(d + at::kReferences, references - 1);
    return references - 1;
  }
  if (!c.calls_out()) {
    c.unpredicted = true;
    return 0;
  }
  reset_bindings(c);
  if (!(g.load8(d + at::kFlags0) & 0x80)) {
    set_depth_surface(c, 0);
    for (uint32_t i = 0; i < kRenderTargets; ++i) set_render_target(c, i, 0);
    c.host.finish();
    for (const uint32_t own : {at::kOwnFrontBuffer, at::kOwnBackBuffer, at::kOwnDepthSurface}) {
      if (const uint32_t surface = g.load32(d + own)) c.call(game::kRelease, surface);
      g.store32(d + own, 0);
    }
    g.store32(g.load32(game::kMainDeviceImport), 0);
  }
  c.call(game::kFree, g.load32(d - 4), kDeviceAttributes);
  c.state.reset();
  return 0;
}

void acquire_thread(Context& c) {
  if (!c.calls_out()) {
    c.unpredicted = true;  // the thread's id is the host's
    return;
  }
  c.guest.store32(c.device() + at::kOwnerThread, uint32_t(c.call(game::kThreadId)));
}

void release_thread(Context& c) {
  std::atomic_thread_fence(std::memory_order_seq_cst);
  c.guest.store32(c.device() + at::kOwnerThread, 0);
}

void adopt(State& s, const Guest& g) {
  visit_values(s, [&](uint32_t offset, auto& value, uint32_t size) {
    if (size == 1) {
      value = g.load8(s.device + offset);
    } else {
      value = g.load32(s.device + offset);
    }
  });
  s.early_depth_allowed = g.load8(s.device + at::kFlags2) & 0x20;
  s.color_format_off_for_depth_only = g.load8(s.device + at::kFlags3) & 8;
  for (uint32_t i = 0; i < 6 * kFetchSlots; ++i) {
    s.sent.fetch[i] = g.load32(s.device + at::kFetchConstants + 4 * i);
  }
  for (uint32_t i = 0; i < 8 * kShaderConstants; ++i) {
    s.sent.constants[i] = g.load32(s.device + at::kVertexConstants + 4 * i);
  }
  for (uint32_t i = 0; i < kBoolLoopWords; ++i) {
    s.sent.bool_loop[i] = g.load32(s.device + at::kBoolLoopConstants + 4 * i);
  }
}

}  // namespace bf::device
