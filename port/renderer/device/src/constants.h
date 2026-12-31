// Shader constants and the GPU ownership path (task T-0040).
#pragma once
#include "context.h"

namespace bf::device {

void set_float_constants(Context& c, uint32_t area, uint32_t mask, uint32_t start, uint32_t data, uint32_t count,
                         uint64_t dirty_bits);
void set_bool_constants(Context& c, uint32_t area, uint32_t start, uint32_t data, uint32_t count);
void set_loop_constants(Context& c, uint32_t area, uint32_t start, uint32_t data, uint32_t count);
void set_clip_plane(Context& c, uint32_t plane, uint32_t data);

void disown_all(Context& c);
uint32_t begin_constant_write(Context& c, uint32_t type, uint32_t first, uint32_t count);
void load_shaders(Context& c, uint32_t vertex_shader, uint32_t pixel_shader, uint32_t constants);
// Records where the engine writes constants. The observer calls it with the original's answer.
void note_constant_write(State& s, uint32_t type, uint32_t first, uint32_t count, uint32_t address);

}  // namespace bf::device
