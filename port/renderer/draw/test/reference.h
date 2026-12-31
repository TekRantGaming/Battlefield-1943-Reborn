// The interface between the test of the primitives (test_primitives.cpp, our code) and the SDK's
// PrimitiveProcessor (sdk_primitives.cpp, built only by run.py against the SDK in local/). Plain types only, so
// the two sides share no header.
#pragma once
#include <cstdint>
#include <vector>

namespace ref {

struct Caps {
  bool full_32bit_indices, triangle_fans, line_loops, quad_lists, point_sprites, rectangle_lists;
};

struct Registers {
  uint32_t initiator, dma_base, dma_size, reset_index, mode_control, output_path, hos_control;
};

struct Result {
  uint32_t guest_type, host_type, vertex_shader, tessellation;
  uint32_t guest_count, host_count, line_loop_closing_index;
  uint32_t source;  // the SDK's ProcessedIndexBufferType
  uint32_t guest_base, format, shader_endian;
  bool reset;
  uint64_t handle;              // builtin: byte offset; converted: the block's number
  std::vector<uint8_t> indices; // converted: the block's bytes
};

// Makes the SDK's processor with these capabilities over guest physical memory at `physical` (bytes in guest
// byte order). Returns false if it does not start.
bool start(const Caps& caps, uint8_t* physical);
const std::vector<uint8_t>& builtin();
// Forgets the frame: the converted blocks and the SDK's cache of results.
void end_frame();
bool process(const Registers& registers, Result& out);
void stop();

}  // namespace ref
