// The reference side of the test of the primitives (task T-0041). Built only by run.py, with the SDK's own
// primitive_processor.cpp from local/ (never committed). It drives the SDK's PrimitiveProcessor as
// NativeXRenderer's Primitives class does (read there): the built in buffer, and converted blocks placed with the
// same alignment to the guest address.
//
// The SDK's Memory and SharedMemory are not built. The processor uses only TranslatePhysical, which is inline,
// the watch registration, which is answered here and never calls back, and RequestRange, answered here.
#include "reference.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

// The test reaches into Memory and the processor for what NativeXRenderer reaches through its subclass and
// Reborn's start. Layout does not change with access control.
#define private public
#define protected public
#include <rex/system/xmemory.h>
#include <rex/graphics/primitive_processor.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/shared_memory.h>
#include <rex/cvar.h>
#include <rex/logging/api.h>
#include <rex/math.h>
#undef private
#undef protected

namespace rg = rex::graphics;
namespace xe = rex::graphics::xenos;

// What the processor calls of the classes the test does not build.
namespace rex::memory {
void* Memory::RegisterPhysicalMemoryInvalidationCallback(PhysicalMemoryInvalidationCallback, void*) {
  static int handle;
  return &handle;
}
void Memory::UnregisterPhysicalMemoryInvalidationCallback(void*) {}
void Memory::EnablePhysicalMemoryAccessCallbacks(uint32_t, uint32_t, bool, bool) {}
}  // namespace rex::memory

// The cvars keep their defaults and nothing is logged, as in Reborn with the default settings.
namespace rex::cvar {
std::optional<size_t> RegisterFlag(FlagEntry) { return std::nullopt; }
void UnregisterFlag(std::string_view) {}
void FlagRegistrar::apply_(std::function<void(FlagEntry&)>) {}
}  // namespace rex::cvar

namespace rex {
LogCategoryId RegisterLogCategory(const char*) { return LogCategoryId(0); }
spdlog::logger* GetLoggerRaw(LogCategoryId) { return nullptr; }
bool bit_scan_forward(uint64_t v, uint32_t* out) {
  if (!v) return false;
  *out = uint32_t(__builtin_ctzll(v));
  return true;
}
}  // namespace rex

namespace rex::graphics {
RegisterFile::RegisterFile() { std::memset(values, 0, sizeof(values)); }
bool SharedMemory::RequestRange(uint32_t, uint32_t) { return true; }
}  // namespace rex::graphics

namespace ref {
namespace {

struct Block {
  std::unique_ptr<uint8_t[]> storage;
  uint8_t* data;
  uint32_t bytes;
};

class Processor final : public rg::PrimitiveProcessor {
 public:
  Processor(const rg::RegisterFile& registers, rex::memory::Memory& memory, rg::SharedMemory& shared)
      : PrimitiveProcessor(registers, memory, shared) {}
  ~Processor() override { ShutdownCommon(); }

  bool InitializeBuiltinIndexBuffer(size_t size_bytes, std::function<void(void*)> fill) override {
    builtin.assign(size_bytes, 0);
    fill(builtin.data());
    return true;
  }
  void* RequestHostConvertedIndexBufferForCurrentFrame(xe::IndexFormat format, uint32_t count, bool coalign,
                                                       uint32_t original, size_t& handle) override {
    const uint32_t size = (format == xe::IndexFormat::kInt16 ? 2 : 4) * count;
    Block b;
    b.storage = std::make_unique<uint8_t[]>(size + 64);
    uint8_t* at = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(b.storage.get()) + 15) & ~uintptr_t(15));
    if (coalign) at += GetSimdCoalignmentOffset(at, original);
    b.data = at;
    b.bytes = size;
    handle = blocks.size();
    blocks.push_back(std::move(b));
    return at;
  }

  std::vector<uint8_t> builtin;
  std::vector<Block> blocks;
};

rg::RegisterFile* g_registers;
rex::memory::Memory* g_memory;
alignas(64) unsigned char g_memory_storage[sizeof(rex::memory::Memory)];
alignas(64) unsigned char g_shared_storage[sizeof(rg::SharedMemory)];
Processor* g_processor;

}  // namespace

bool start(const Caps& caps, uint8_t* physical) {
  g_registers = new rg::RegisterFile();
  std::memset(g_memory_storage, 0, sizeof(g_memory_storage));
  g_memory = reinterpret_cast<rex::memory::Memory*>(g_memory_storage);
  g_memory->physical_membase_ = physical;
  auto* shared = reinterpret_cast<rg::SharedMemory*>(g_shared_storage);
  g_processor = new Processor(*g_registers, *g_memory, *shared);
  return g_processor->InitializeCommon(caps.full_32bit_indices, caps.triangle_fans, caps.line_loops,
                                       caps.quad_lists, caps.point_sprites, caps.rectangle_lists);
}

const std::vector<uint8_t>& builtin() { return g_processor->builtin; }

void end_frame() {
  g_processor->ClearPerFrameCache();
  g_processor->blocks.clear();
}

bool process(const Registers& r, Result& out) {
  using namespace rex::graphics;
  rg::RegisterFile& f = *g_registers;
  f[XE_GPU_REG_VGT_DRAW_INITIATOR] = r.initiator;
  f[XE_GPU_REG_VGT_DMA_BASE] = r.dma_base;
  f[XE_GPU_REG_VGT_DMA_SIZE] = r.dma_size;
  f[XE_GPU_REG_VGT_MULTI_PRIM_IB_RESET_INDX] = r.reset_index;
  f[XE_GPU_REG_PA_SU_SC_MODE_CNTL] = r.mode_control;
  f[XE_GPU_REG_VGT_OUTPUT_PATH_CNTL] = r.output_path;
  f[XE_GPU_REG_VGT_HOS_CNTL] = r.hos_control;
  rg::PrimitiveProcessor::ProcessingResult p;
  if (!g_processor->Process(p)) return false;
  out.guest_type = uint32_t(p.guest_primitive_type);
  out.host_type = uint32_t(p.host_primitive_type);
  out.vertex_shader = uint32_t(p.host_vertex_shader_type);
  out.tessellation = uint32_t(p.tessellation_mode);
  out.guest_count = p.guest_draw_vertex_count;
  out.host_count = p.host_draw_vertex_count;
  out.line_loop_closing_index = p.line_loop_closing_index;
  out.source = uint32_t(p.index_buffer_type);
  out.guest_base = p.guest_index_base;
  out.format = uint32_t(p.host_index_format);
  out.shader_endian = uint32_t(p.host_shader_index_endian);
  out.reset = p.host_primitive_reset_enabled;
  out.handle = p.host_index_buffer_handle;
  out.indices.clear();
  if (p.index_buffer_type == rg::PrimitiveProcessor::kHostConverted) {
    const Block& b = g_processor->blocks.at(p.host_index_buffer_handle);
    out.indices.assign(b.data, b.data + b.bytes);
  }
  return true;
}

void stop() {
  delete g_processor;
  delete g_registers;
}

}  // namespace ref
