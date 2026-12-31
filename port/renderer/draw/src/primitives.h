// Primitive types and index data of a draw on the host (task T-0041, point 2). Nothing from the game and nothing
// of ReXGlue is in this file.
//
// A guest draw names a primitive type, an index source and, for indexed draws, a guest index buffer. The host
// cannot draw every guest type, so some are converted. The decisions and the data are the ones the SDK's
// PrimitiveProcessor makes today under NativeXRenderer (docs/renderer-draw.md, "Primitives"), so that the host
// shaders T-0043 prepared (whose key holds the host vertex shader type and the index endian) stay right:
//
// - triangle fans, line loops and quad lists become lists and strips (no host fans, loops or quads);
// - point lists and rectangle lists are drawn as strips of two triangles, expanded in the vertex shader;
// - guest indices stay in guest byte order; the vertex shader swaps them by the endian the result names;
// - a primitive reset index other than the host's is replaced in a converted copy.
//
// The result is checked against the SDK's own code by test/run.py.
#pragma once
#include <cstdint>
#include <vector>

namespace bf::render::draw {

// VGT_DRAW_INITIATOR's primitive types.
enum class Primitive : uint32_t {
  kNone = 0x00,
  kPointList = 0x01,
  kLineList = 0x02,
  kLineStrip = 0x03,
  kTriangleList = 0x04,
  kTriangleFan = 0x05,
  kTriangleStrip = 0x06,
  kTriangleWithWFlags = 0x07,
  kRectangleList = 0x08,
  kLineLoop = 0x0C,
  kQuadList = 0x0D,
  kQuadStrip = 0x0E,
  kPolygon = 0x0F,
  kExplicitStart = 0x10,  // from here the major mode counts as explicit
  kLinePatch = 0x10,
  kTrianglePatch = 0x11,
  kQuadPatch = 0x12,
  k2DLineStrip = 0x15,
  k2DTriStrip = 0x16,
};

// What the host vertex shader is, with the numbers of the SDK's Shader::HostVertexShaderType: T-0043's shader
// keys hold this number.
enum class VertexShaderType : uint32_t {
  kVertex = 0,
  kLineDomainControlPointIndexed = 1,
  kLineDomainPatchIndexed = 2,
  kTriangleDomainControlPointIndexed = 3,
  kTriangleDomainPatchIndexed = 4,
  kQuadDomainControlPointIndexed = 5,
  kQuadDomainPatchIndexed = 6,
  kPointListAsTriangleStrip = 9,
  kRectangleListAsTriangleStrip = 10,
};

enum class Endian : uint32_t { kNone = 0, k8in16 = 1, k8in32 = 2, k16in32 = 3 };
enum class IndexFormat : uint32_t { k16 = 0, k32 = 1 };
enum class Tessellation : uint32_t { kDiscrete = 0, kContinuous = 1, kAdaptive = 2 };

// Where the host draw takes its indices from.
enum class IndexSource : uint32_t {
  kNone = 0,             // no index buffer: the host draws vertices in order
  kGuest = 1,            // the guest's own index buffer, at guest_base in guest memory
  kConverted = 2,        // a converted copy in this frame's converted data
  kBuiltinForAuto = 3,   // the built in buffer, for an auto indexed draw
  kBuiltinForGuest = 4,  // the built in buffer; the vertex shader reads the guest's indices itself
};

// The registers a draw's index work reads, as the library sends them with the draw.
struct GuestDraw {
  uint32_t initiator = 0;     // VGT_DRAW_INITIATOR
  uint32_t dma_base = 0;      // VGT_DMA_BASE, a guest physical address
  uint32_t dma_size = 0;      // VGT_DMA_SIZE: index count and swap mode
  uint32_t reset_index = 0;   // VGT_MULTI_PRIM_IB_RESET_INDX
  uint32_t mode_control = 0;  // PA_SU_SC_MODE_CNTL (bit 21: multiple primitives with a reset index)
  uint32_t output_path = 0;   // VGT_OUTPUT_PATH_CNTL
  uint32_t hos_control = 0;   // VGT_HOS_CNTL (the tessellation mode)
};

struct HostDraw {
  Primitive guest_type = Primitive::kNone;
  Primitive host_type = Primitive::kNone;
  VertexShaderType vertex_shader = VertexShaderType::kVertex;
  Tessellation tessellation = Tessellation::kDiscrete;
  uint32_t guest_count = 0;  // indices or vertices the guest draws
  uint32_t host_count = 0;   // indices or vertices the host draws
  uint32_t line_loop_closing_index = 0;
  IndexSource source = IndexSource::kNone;
  uint32_t guest_base = 0;  // the guest index buffer, aligned to its index size
  uint32_t guest_bytes = 0;  // bytes of guest indices at guest_base the draw reads (0 without guest indices)
  IndexFormat format = IndexFormat::k16;
  Endian shader_endian = Endian::kNone;  // the swap the vertex shader applies to each index
  bool reset = false;                    // the host's primitive restart
  uint32_t offset = 0;  // bytes: into the built in buffer, or into the frame's converted data
};

// What the host draws directly. NativeXRenderer's choice is the default: 32 bit indices in full, and nothing else.
struct Capabilities {
  bool full_32bit_indices = true;
  bool triangle_fans = false;
  bool line_loops = false;
  bool quad_lists = false;
  bool point_sprites = false;    // without expansion in the vertex shader
  bool rectangle_lists = false;  // without expansion in the vertex shader
};

// Why a draw is not drawn. The cases are the SDK's, where it gives up on a draw.
enum class Refusal : uint32_t {
  kNone = 0,
  kTessellationMode,  // a tessellated type with a mode the host has no shader for
  kPrimitiveType,     // a type the host cannot draw
  kIndexSource,       // an immediate index source
  kOutOfMemory,       // the index buffer goes past the 512 MiB of physical memory
  kAdaptiveNoIndices, // adaptive tessellation needs its factors in an index buffer
  kAdaptive16Bit,     // and they are 32 bit floats
};

class Primitives {
 public:
  static constexpr uint32_t kPhysicalBytes = 1u << 29;

  explicit Primitives(const Capabilities& capabilities = Capabilities());

  const Capabilities& capabilities() const { return caps_; }
  // The built in index buffer, made once: what the host uploads into its own buffer.
  const std::vector<uint8_t>& builtin() const { return builtin_; }
  // The converted indices of this frame so far. A HostDraw with kConverted points into it.
  const std::vector<uint8_t>& converted() const { return converted_; }
  // Between frames: forgets the frame's converted data.
  void end_frame() { converted_.clear(); }

  // Works out the host draw. `physical` is guest physical address 0 on the host; guest data there is in guest
  // byte order. Returns false, with the reason, when the draw cannot be drawn.
  bool process(const GuestDraw& draw, const uint8_t* physical, HostDraw& out, Refusal* refusal = nullptr);
  // Its first step alone, which is all a pipeline depends on: the type the host draws and the kind of vertex shader.
  bool host_kind(const GuestDraw& draw, Primitive& host_type, VertexShaderType& vertex_shader,
                 Refusal* refusal = nullptr) const;

  static constexpr uint32_t two_triangle_strip_count(uint32_t strips) {
    return 4 * strips + ((strips > 1 ? strips : 1) - 1);
  }
  static constexpr uint32_t fan_list_count(uint32_t n) { return n > 2 ? (n - 2) * 3 : 0; }
  static constexpr uint32_t loop_strip_count(uint32_t n) { return n > 1 ? n + 1 : 0; }
  static constexpr uint32_t quad_list_count(uint32_t n) { return (n / 4) * 6; }

 private:
  uint8_t* reserve(IndexFormat format, uint32_t count, uint32_t& offset);

  Capabilities caps_;
  std::vector<uint8_t> builtin_;
  std::vector<uint8_t> converted_;
  uint32_t strips_offset_ = UINT32_MAX;
  uint32_t fans_offset_ = UINT32_MAX;
  uint32_t quads_offset_ = UINT32_MAX;
};

const char* refusal_name(Refusal refusal);

}  // namespace bf::render::draw
